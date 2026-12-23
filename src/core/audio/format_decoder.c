#include "core/audio/decoder_private.h"
#include "core/audio/pcm_file.h"
#include "nuno/track_tags.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_BUFFER_SIZE 4096u

static const DecoderBackend* backend_for_format(enum AudioFormatType format_type) {
    switch (format_type) {
        case AUDIO_FORMAT_MP3:
            return &Mp3Backend;
        case AUDIO_FORMAT_FLAC:
            return &FlacBackend;
        case AUDIO_FORMAT_WAV:
        case AUDIO_FORMAT_AIFF:
            return &PcmBackend;
        case AUDIO_FORMAT_AAC:
        case AUDIO_FORMAT_ALAC:
            return &M4aBackend;
        default:
            return NULL;
    }
}

// Audio format detection
enum FormatDecoderError detect_audio_format(const uint8_t* header, size_t size, AudioFormatInfo* info) {
    if (!header || !info || size < 4) {
        return FD_ERROR_INVALID_FORMAT;
    }

    // Check for FLAC format ("fLaC" marker)
    if (memcmp(header, "fLaC", 4) == 0) {
        info->format_type = AUDIO_FORMAT_FLAC;
        return FD_ERROR_NONE;
    }

    bool aiff;
    if (size >= 12 && PcmFile_Recognise(header, &aiff)) {
        info->format_type = aiff ? AUDIO_FORMAT_AIFF : AUDIO_FORMAT_WAV;
        return FD_ERROR_NONE;
    }

    // An MP4 file starts with one of a few boxes. Which codec is in it comes later.
    if (size >= 8 && (memcmp(header + 4, "ftyp", 4) == 0 || memcmp(header + 4, "moov", 4) == 0 ||
                      memcmp(header + 4, "mdat", 4) == 0)) {
        info->format_type = AUDIO_FORMAT_AAC;
        return FD_ERROR_NONE;
    }

    // Otherwise look for an MP3 frame. Some files have padding before the first
    // one; whether it really is a frame is for the decoder to find out.
    for (size_t i = 0; i + 4 <= size; i++) {
        if (header[i] == 0xFF && (header[i + 1] & 0xE0) == 0xE0) {
            info->format_type = AUDIO_FORMAT_MP3;
            return FD_ERROR_NONE;
        }
    }

    return FD_ERROR_INVALID_FORMAT;
}

// Default decoder configuration
static const DecoderConfig default_config = {
    .seeking_behavior = SEEK_ACCURATE,
    .error_mode = ERROR_TOLERANT,
    .buffer_size = 16384,
    .use_float_output = true,
    .enable_replaygain = false,
    .replaygain_preamp = 0.0f,
    .enable_gapless = true,
    .enable_caching = true,
    .cache_size = 1024 * 1024,  // 1MB cache
    .target_sample_rate = 0,    // Native sample rate
    .target_bit_depth = 0       // Native bit depth
};

// Format-specific capabilities
static const DecoderCapabilities mp3_capabilities = {
    .max_sample_rate = 48000,
    .min_sample_rate = 8000,
    .supported_depths = {BIT_DEPTH_16, BIT_DEPTH_FLOAT, 0, 0},
    .max_channels = 2,
    .supports_vbr = true,
    .supports_seeking = true,
    .supports_streaming = true,
    .supports_gapless = true,
    .supports_replaygain = true,
    .max_buffer_size = 1024 * 1024 * 10  // 10MB
};

static const DecoderCapabilities flac_capabilities = {
    .max_sample_rate = 192000,
    .min_sample_rate = 8000,
    .supported_depths = {BIT_DEPTH_16, BIT_DEPTH_24, BIT_DEPTH_FLOAT, 0},
    .max_channels = 8,
    .supports_vbr = false,
    .supports_seeking = true,
    .supports_streaming = false,
    .supports_gapless = true,
    .supports_replaygain = true,
    .max_buffer_size = 1024 * 1024 * 20  // 20MB
};

static const DecoderCapabilities wav_capabilities = {
    .max_sample_rate = 192000,
    .min_sample_rate = 8000,
    .supported_depths = {BIT_DEPTH_8, BIT_DEPTH_16, BIT_DEPTH_24, BIT_DEPTH_32},
    .max_channels = 8,
    .supports_vbr = false,
    .supports_seeking = true,
    .supports_streaming = false,
    .supports_gapless = true,
    .supports_replaygain = false,
    .max_buffer_size = 1024 * 1024 * 50  // 50MB
};

static const DecoderCapabilities aac_capabilities = {
    .max_sample_rate = 96000,
    .min_sample_rate = 8000,
    .supported_depths = {BIT_DEPTH_16, BIT_DEPTH_FLOAT, 0, 0},
    .max_channels = 8,
    .supports_vbr = true,
    .supports_seeking = true,
    .supports_streaming = true,
    .supports_gapless = false,
    .supports_replaygain = false,
    .max_buffer_size = 1024 * 1024 * 10  // 10MB
};

static const DecoderCapabilities ogg_capabilities = {
    .max_sample_rate = 192000,
    .min_sample_rate = 8000,
    .supported_depths = {BIT_DEPTH_16, BIT_DEPTH_FLOAT, 0, 0},
    .max_channels = 8,
    .supports_vbr = true,
    .supports_seeking = true,
    .supports_streaming = true,
    .supports_gapless = true,
    .supports_replaygain = true,
    .max_buffer_size = 1024 * 1024 * 10  // 10MB
};

// Buffer requirement constants for MP3
#define MP3_MIN_BUFFER_SIZE (2 * 1152 * 2 * sizeof(float))  // 2 frames * max samples per frame * stereo * float size
#define MP3_OPTIMAL_BUFFER_SIZE (32 * 1152 * 2 * sizeof(float))  // 32 frames worth of data
#define MP3_MAX_FRAME_SIZE (1152 * 2 * sizeof(float))  // Max samples per frame * stereo * float size
#define MP3_FRAMES_PER_BUFFER 32  // Recommended frames per buffer

// Buffer requirement constants for FLAC
#define FLAC_MIN_BUFFER_SIZE (4096 * 8 * sizeof(float))  // Minimum block size * max channels * float size
#define FLAC_OPTIMAL_BUFFER_SIZE (65536 * 8 * sizeof(float))  // Optimal for efficient decoding
#define FLAC_MAX_FRAME_SIZE (65536 * 8 * sizeof(float))  // Maximum block size * max channels * float size
#define FLAC_FRAMES_PER_BUFFER 4  // FLAC frames are larger, so fewer per buffer

// Buffer requirement constants for WAV
#define WAV_MIN_BUFFER_SIZE (1024 * 8 * sizeof(float))
#define WAV_OPTIMAL_BUFFER_SIZE (8192 * 8 * sizeof(float))
#define WAV_MAX_FRAME_SIZE (4096 * 8 * sizeof(float))
#define WAV_FRAMES_PER_BUFFER 8

// Buffer requirement constants for AAC
#define AAC_MIN_BUFFER_SIZE (1024 * 8 * sizeof(float))
#define AAC_OPTIMAL_BUFFER_SIZE (8192 * 8 * sizeof(float))
#define AAC_MAX_FRAME_SIZE (2048 * 8 * sizeof(float))
#define AAC_FRAMES_PER_BUFFER 16

// Buffer requirement constants for OGG
#define OGG_MIN_BUFFER_SIZE (1024 * 8 * sizeof(float))
#define OGG_OPTIMAL_BUFFER_SIZE (8192 * 8 * sizeof(float))
#define OGG_MAX_FRAME_SIZE (4096 * 8 * sizeof(float))
#define OGG_FRAMES_PER_BUFFER 8

FormatDecoder* format_decoder_create(void) {
    FormatDecoder* decoder = (FormatDecoder*)calloc(1, sizeof(FormatDecoder));
    if (!decoder) return NULL;

    decoder->gain = 1.0f;
    decoder->factor = 1u;
    memcpy(&decoder->config, &default_config, sizeof(DecoderConfig));
    return decoder;
}

/* Find out what the file is. By itself, to have its buffer off the stack again
 * before the decoder needs a lot of that. */
static __attribute__((noinline)) bool recognise(FormatDecoder* decoder) {
    if (fseek(decoder->file, 0, SEEK_END) != 0 || (decoder->file_size = ftell(decoder->file)) < 0) {
        return decoder_fail(decoder, FD_ERROR_FILE_READ);
    }

    // Look past any tag: with cover art that can be megabytes long
    uint8_t header[1024];
    decoder->audio_start = TrackTags_AudioOffset(decoder->file);
    if (fseek(decoder->file, decoder->audio_start, SEEK_SET) != 0) {
        return decoder_fail(decoder, FD_ERROR_FILE_READ);
    }
    size_t bytes_read = fread(header, 1, sizeof(header), decoder->file);
    if (detect_audio_format(header, bytes_read, &decoder->format_info) != FD_ERROR_NONE) {
        // MP3 has no marker of its own, and there may be more padding than this
        decoder->format_info.format_type = AUDIO_FORMAT_MP3;
    }
    return true;
}

static bool open_backend(FormatDecoder* decoder) {
    if (!recognise(decoder)) {
        return false;
    }
    decoder->backend = backend_for_format(decoder->format_info.format_type);
    if (!decoder->backend || !decoder->backend->open(decoder)) {
        return false;
    }

    decoder->factor = Upsampler_Factor(decoder->source_rate);
    if (decoder->factor == 0u || decoder->channels == 0u || decoder->channels > 8u) {
        return false;  // the DAC cannot play this
    }
    if (decoder->factor > 1u) {
        decoder->upsampler = Upsampler_Create(decoder->factor, decoder->channels);
        if (!decoder->upsampler) {
            return decoder_fail(decoder, FD_ERROR_MEMORY);
        }
    }
    decoder->format_info.sampling_rate = decoder->source_rate;
    decoder->format_info.channel_mode = (uint8_t)decoder->channels;
    return true;
}

/* Everything that takes memory. What is known about the file stays. */
static void release(FormatDecoder* decoder) {
    if (decoder->backend) {
        decoder->backend->close(decoder);
        decoder->backend = NULL;
        decoder->state = NULL;
    }
    Upsampler_Destroy(decoder->upsampler);
    decoder->upsampler = NULL;
    if (decoder->file) {
        fclose(decoder->file);
        decoder->file = NULL;
    }
}

static bool open_file(FormatDecoder* decoder, const char* path) {
    decoder->last_error = FD_ERROR_NONE;
    decoder->file = fopen(path, "rb");
    if (!decoder->file) {
        return decoder_fail(decoder, FD_ERROR_FILE_NOT_FOUND);
    }
    // The C library of the device would read 1 KB at a time, which takes the card
    // hundreds of commands a second at the highest rates.
    (void)setvbuf(decoder->file, NULL, _IOFBF, FILE_BUFFER_SIZE);
    if (!open_backend(decoder)) {
        release(decoder);
        return decoder_fail(decoder, decoder->last_error != FD_ERROR_NONE ? decoder->last_error
                                                                          : FD_ERROR_INVALID_FORMAT);
    }
    return true;
}

/*
 * At every change of track the next file is opened before the decoder of the last
 * one is gone, and the device does not have the memory for two of any kind. If a
 * file does not open, the others are set aside for it. They open theirs again if
 * they are still needed, which is rare: only to seek back from the end, or in a
 * crossfade. Like everything here this is for one thread at a time, or a lock.
 */
static FormatDecoder* s_open;

static bool make_room(void) {
    bool any = false;
    for (FormatDecoder* other = s_open; other; other = other->next) {
        if (!other->set_aside) {
            release(other);
            other->set_aside = any = true;
        }
    }
    return any;
}

bool format_decoder_open(FormatDecoder* decoder, const char* filepath) {
    if (!decoder || !filepath) {
        if (decoder) decoder->last_error = FD_ERROR_INVALID_PARAM;
        return false;
    }

    format_decoder_close(decoder);
    decoder->position = 0;
    memset(&decoder->format_info, 0, sizeof(decoder->format_info));

    // Any reason will do for another try: not all of them can be told apart
    // from a lack of memory, such as running out of files
    if (!open_file(decoder, filepath) && !(make_room() && open_file(decoder, filepath))) {
        enum FormatDecoderError error = decoder->last_error;
        format_decoder_close(decoder);
        return decoder_fail(decoder, error);
    }

    decoder->initialized = true;
    size_t size = strlen(filepath) + 1u;
    decoder->path = malloc(size);
    if (decoder->path) { // or else it stays as it is
        memcpy(decoder->path, filepath, size);
        decoder->next = s_open;
        s_open = decoder;
    }
    return true;
}

/* What the upsampler reads from. */
static size_t read_source(void* context, float* buffer, size_t frames) {
    FormatDecoder* decoder = context;
    return decoder->backend->read(decoder, buffer, frames);
}

static void seek_to(FormatDecoder* decoder, uint64_t target);

/* Undo make_room(), as far as that is possible. */
static bool resume(FormatDecoder* decoder) {
    if (!decoder->set_aside) return true;

    const uint32_t rate = decoder->source_rate, channels = decoder->channels;
    const uint64_t length = decoder->source_length;
    bool good = open_file(decoder, decoder->path) &&
                decoder->source_rate == rate && decoder->channels == channels;
    if (!good) {
        release(decoder);
        decoder->source_rate = rate;
        decoder->channels = channels;
        decoder->source_length = length;
        decoder->at_end = true;
        return false;
    }
    decoder->set_aside = false;
    return true;
}

size_t format_decoder_read(FormatDecoder* decoder, float* buffer, size_t frames) {
    if (!decoder || !decoder->initialized || !buffer || decoder->at_end) return 0;
    if (decoder->set_aside) {
        if (!resume(decoder)) return 0;
        seek_to(decoder, decoder->position);
        if (decoder->at_end) return 0;
    }

    size_t frames_read = 0;
    while (frames_read < frames) {
        float* out = buffer + frames_read * decoder->channels;
        size_t wanted = frames - frames_read;
        size_t got = decoder->upsampler
            ? Upsampler_Read(decoder->upsampler, read_source, decoder, out, wanted)
            : decoder->backend->read(decoder, out, wanted);
        if (got == 0) {
            decoder->at_end = true;
            break;
        }
        frames_read += got;
    }

    const float gain = decoder->gain;
    if (gain != 1.0f) {
        for (size_t i = 0; i < frames_read * decoder->channels; i++) {
            buffer[i] *= gain;
        }
    }
    decoder->position += frames_read;
    return frames_read;
}

void format_decoder_set_gain(FormatDecoder* decoder, float linear) {
    if (decoder && linear >= 0.0f && linear <= 1000.0f) {
        decoder->gain = linear;
    }
}

uint64_t format_decoder_get_length(const FormatDecoder* decoder) {
    return (decoder && decoder->initialized) ? decoder->source_length * decoder->factor : 0u;
}

/* An estimated length, or place after a seek, must not take us past the end. */
size_t format_decoder_get_position(const FormatDecoder* decoder) {
    if (!decoder) return 0U;
    uint64_t length = format_decoder_get_length(decoder);
    return (size_t)((length > 0u && decoder->position > length) ? length : decoder->position);
}

void format_decoder_seek(FormatDecoder* decoder, size_t frame_position) {
    if (!decoder || !decoder->initialized) return;

    decoder->last_error = FD_ERROR_NONE;
    if (!resume(decoder)) return;

    uint64_t target = frame_position;
    if (decoder->config.seeking_behavior == SEEK_FAST) {
        target -= target % 1024u;
    }
    seek_to(decoder, target);
}

static void seek_to(FormatDecoder* decoder, uint64_t target) {
    uint64_t length = format_decoder_get_length(decoder);
    decoder->at_end = (length > 0u && target >= length);
    if (decoder->at_end) {
        decoder->position = length;
        return;
    }

    uint64_t source = decoder->upsampler ? Upsampler_Seek(decoder->upsampler, target) : target;
    if (!decoder->backend->seek(decoder, source) && decoder->last_error == FD_ERROR_NONE) {
        decoder->last_error = FD_ERROR_DECODE;
    }

    // Keep the public position in sync with the requested target.
    decoder->position = target;
}

void format_decoder_close(FormatDecoder* decoder) {
    if (!decoder) return;

    for (FormatDecoder** link = &s_open; *link; link = &(*link)->next) {
        if (*link == decoder) {
            *link = decoder->next;
            break;
        }
    }
    decoder->next = NULL;
    release(decoder);
    free(decoder->path);
    decoder->path = NULL;
    decoder->set_aside = false;
    decoder->factor = 1u;
    decoder->channels = 0;
    decoder->source_rate = 0;
    decoder->source_length = 0;
    decoder->at_end = false;
    decoder->initialized = false;
}

void format_decoder_destroy(FormatDecoder* decoder) {
    if (!decoder) return;

    format_decoder_close(decoder);
    free(decoder);
}

uint32_t format_decoder_get_channels(const FormatDecoder* decoder) {
    return (decoder && decoder->initialized) ? decoder->channels : 0;
}

uint32_t format_decoder_get_sample_rate(const FormatDecoder* decoder) {
    return (decoder && decoder->initialized) ? decoder->source_rate * decoder->factor : 0;
}

enum AudioFormatType format_decoder_get_format_type(const FormatDecoder* decoder) {
    return decoder ? decoder->format_info.format_type : AUDIO_FORMAT_UNKNOWN;
}

bool format_decoder_get_buffer_requirements(enum AudioFormatType format_type, 
                                           BufferRequirements* requirements) {
    if (!requirements) return false;
    
    switch (format_type) {
        case AUDIO_FORMAT_MP3:
            requirements->min_buffer_size = MP3_MIN_BUFFER_SIZE;
            requirements->optimal_buffer_size = MP3_OPTIMAL_BUFFER_SIZE;
            requirements->max_frame_size = MP3_MAX_FRAME_SIZE;
            requirements->frames_per_buffer = MP3_FRAMES_PER_BUFFER;
            return true;
            
        case AUDIO_FORMAT_FLAC:
            requirements->min_buffer_size = FLAC_MIN_BUFFER_SIZE;
            requirements->optimal_buffer_size = FLAC_OPTIMAL_BUFFER_SIZE;
            requirements->max_frame_size = FLAC_MAX_FRAME_SIZE;
            requirements->frames_per_buffer = FLAC_FRAMES_PER_BUFFER;
            return true;
            
        case AUDIO_FORMAT_WAV:
        case AUDIO_FORMAT_AIFF:
            requirements->min_buffer_size = WAV_MIN_BUFFER_SIZE;
            requirements->optimal_buffer_size = WAV_OPTIMAL_BUFFER_SIZE;
            requirements->max_frame_size = WAV_MAX_FRAME_SIZE;
            requirements->frames_per_buffer = WAV_FRAMES_PER_BUFFER;
            return true;
            
        case AUDIO_FORMAT_AAC:
            requirements->min_buffer_size = AAC_MIN_BUFFER_SIZE;
            requirements->optimal_buffer_size = AAC_OPTIMAL_BUFFER_SIZE;
            requirements->max_frame_size = AAC_MAX_FRAME_SIZE;
            requirements->frames_per_buffer = AAC_FRAMES_PER_BUFFER;
            return true;
            
        case AUDIO_FORMAT_OGG:
            requirements->min_buffer_size = OGG_MIN_BUFFER_SIZE;
            requirements->optimal_buffer_size = OGG_OPTIMAL_BUFFER_SIZE;
            requirements->max_frame_size = OGG_MAX_FRAME_SIZE;
            requirements->frames_per_buffer = OGG_FRAMES_PER_BUFFER;
            return true;
            
        default:
            // For unsupported formats, return false
            return false;
    }
}

bool format_decoder_get_current_buffer_requirements(const FormatDecoder* decoder,
                                                  BufferRequirements* requirements) {
    if (!decoder || !requirements) return false;
    
    // If no file is loaded, return false
    if (!decoder->initialized) return false;
    
    // Get requirements based on the format type of the loaded file
    return format_decoder_get_buffer_requirements(decoder->format_info.format_type, requirements);
}

bool format_decoder_get_capabilities(enum AudioFormatType format_type,
                                    DecoderCapabilities* capabilities) {
    if (!capabilities) return false;
    
    switch (format_type) {
        case AUDIO_FORMAT_MP3:
            memcpy(capabilities, &mp3_capabilities, sizeof(DecoderCapabilities));
            return true;
            
        case AUDIO_FORMAT_FLAC:
            memcpy(capabilities, &flac_capabilities, sizeof(DecoderCapabilities));
            return true;
            
        case AUDIO_FORMAT_WAV:
        case AUDIO_FORMAT_AIFF:
            memcpy(capabilities, &wav_capabilities, sizeof(DecoderCapabilities));
            return true;
            
        case AUDIO_FORMAT_AAC:
            memcpy(capabilities, &aac_capabilities, sizeof(DecoderCapabilities));
            return true;
            
        case AUDIO_FORMAT_OGG:
            memcpy(capabilities, &ogg_capabilities, sizeof(DecoderCapabilities));
            return true;
            
        default:
            return false;
    }
}

bool format_decoder_configure(FormatDecoder* decoder, const DecoderConfig* config) {
    if (!decoder || !config) {
        if (decoder) decoder->last_error = FD_ERROR_INVALID_PARAM;
        return false;
    }
    
    // Validate configuration against capabilities
    if (decoder->initialized) {
        DecoderCapabilities capabilities;
        if (format_decoder_get_capabilities(decoder->format_info.format_type, &capabilities)) {
            // Check if requested sample rate is supported
            if (config->target_sample_rate != 0 && 
                (config->target_sample_rate < capabilities.min_sample_rate || 
                 config->target_sample_rate > capabilities.max_sample_rate)) {
                decoder->last_error = FD_ERROR_INVALID_PARAM;
                return false;
            }
            
            // Check if requested bit depth is supported
            if (config->target_bit_depth != 0) {
                bool supported = false;
                for (int i = 0; i < 4 && capabilities.supported_depths[i] != 0; i++) {
                    if (capabilities.supported_depths[i] == config->target_bit_depth) {
                        supported = true;
                        break;
                    }
                }
                
                if (!supported) {
                    decoder->last_error = FD_ERROR_INVALID_PARAM;
                    return false;
                }
            }
            
            // Check if gapless is supported
            if (config->enable_gapless && !capabilities.supports_gapless) {
                // We'll still accept the configuration but won't enable gapless
                DecoderConfig* mutable_config = (DecoderConfig*)config;
                mutable_config->enable_gapless = false;
            }
            
            // Check if ReplayGain is supported
            if (config->enable_replaygain && !capabilities.supports_replaygain) {
                // We'll still accept the configuration but won't enable ReplayGain
                DecoderConfig* mutable_config = (DecoderConfig*)config;
                mutable_config->enable_replaygain = false;
            }
        }
    }
    
    // Apply configuration
    memcpy(&decoder->config, config, sizeof(DecoderConfig));
    
    return true;
}

bool format_decoder_get_config(const FormatDecoder* decoder, DecoderConfig* config) {
    if (!decoder || !config) return false;
    
    memcpy(config, &decoder->config, sizeof(DecoderConfig));
    return true;
}

enum FormatDecoderError format_decoder_get_last_error(const FormatDecoder* decoder) {
    return decoder ? decoder->last_error : FD_ERROR_INVALID_PARAM;
}

const char* format_decoder_error_string(enum FormatDecoderError error) {
    switch (error) {
        case FD_ERROR_NONE: return "No error";
        case FD_ERROR_INVALID_PARAM: return "Invalid parameter";
        case FD_ERROR_FILE_NOT_FOUND: return "File not found";
        case FD_ERROR_FILE_READ: return "File read error";
        case FD_ERROR_INVALID_FORMAT: return "Invalid audio format";
        case FD_ERROR_MEMORY: return "Memory allocation failed";
        case FD_ERROR_DECODE: return "Decoding error";
        default: return "Unknown error";
    }
}
