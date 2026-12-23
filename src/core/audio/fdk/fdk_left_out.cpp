/*
 * Compiled in place of three parts of the AAC decoder: MPEG Surround, MPEG-D
 * dynamic range control (which only comes with xHE-AAC) and the limiter. None of
 * them has anything to do for the files that aac_codec.c lets through, but the
 * decoder opens them all the same, for some 95 KB of memory per file and 100 KB
 * of code. These are the functions that it calls.
 */
#include "FDK_drcDecLib.h"
#include "limiter.h"
#include "sac_dec_lib.h"

/* --- MPEG Surround: not there, and says so when asked for --------------- */

SACDEC_ERROR mpegSurroundDecoder_Open(CMpegSurroundDecoder **, int, HANDLE_FDK_QMF_DOMAIN) { return MPS_OK; }
void mpegSurroundDecoder_Close(CMpegSurroundDecoder *) {}
SACDEC_ERROR mpegSurroundDecoder_FreeMem(CMpegSurroundDecoder *) { return MPS_OK; }
int mpegSurroundDecoder_GetLibInfo(LIB_INFO *) { return 0; }
UINT mpegSurroundDecoder_GetDelay(const CMpegSurroundDecoder *) { return 0u; }
SACDEC_ERROR mpegSurroundDecoder_IsPseudoLR(CMpegSurroundDecoder *, int *) { return MPS_OK; }

SAC_INSTANCE_AVAIL mpegSurroundDecoder_IsFullMpegSurroundDecoderInstanceAvailable(CMpegSurroundDecoder *) {
    return SAC_INSTANCE_NOT_FULL_AVAILABLE;
}
SACDEC_ERROR mpegSurroundDecoder_Config(CMpegSurroundDecoder *, HANDLE_FDK_BITSTREAM, AUDIO_OBJECT_TYPE,
                                        INT, INT, INT, INT, INT, INT, const UCHAR, UCHAR *) {
    return MPS_UNSUPPORTED_CONFIG;
}
SACDEC_ERROR mpegSurroundDecoder_ConfigureQmfDomain(CMpegSurroundDecoder *, SAC_INPUT_CONFIG, UINT,
                                                    AUDIO_OBJECT_TYPE) {
    return MPS_UNSUPPORTED_CONFIG;
}
int mpegSurroundDecoder_ParseNoHeader(CMpegSurroundDecoder *, HANDLE_FDK_BITSTREAM, int *, int) {
    return MPS_UNSUPPORTED_CONFIG;
}
int mpegSurroundDecoder_Parse(CMpegSurroundDecoder *, HANDLE_FDK_BITSTREAM, int *, AUDIO_OBJECT_TYPE, int,
                              int, int) {
    return MPS_UNSUPPORTED_CONFIG;
}
int mpegSurroundDecoder_Apply(CMpegSurroundDecoder *, PCM_MPS *, PCM_MPS *, const int, int, int *, int *, int,
                              AUDIO_OBJECT_TYPE, AUDIO_CHANNEL_TYPE[], UCHAR[],
                              const FDK_channelMapDescr *const, const INT, INT *) {
    return MPS_UNSUPPORTED_CONFIG;
}
SACDEC_ERROR mpegSurroundDecoder_SetParam(CMpegSurroundDecoder *, const SACDEC_PARAM, const INT) {
    return MPS_OK;
}

/* --- Dynamic range control: never active ---------------------------------- */

DRC_DEC_ERROR FDK_drcDec_Open(HANDLE_DRC_DECODER *, const DRC_DEC_FUNCTIONAL_RANGE) { return DRC_DEC_OK; }
DRC_DEC_ERROR FDK_drcDec_Close(HANDLE_DRC_DECODER *) { return DRC_DEC_OK; }
DRC_DEC_ERROR FDK_drcDec_Init(HANDLE_DRC_DECODER, const int, const int, const int) { return DRC_DEC_OK; }
DRC_DEC_ERROR FDK_drcDec_SetCodecMode(HANDLE_DRC_DECODER, const DRC_DEC_CODEC_MODE) { return DRC_DEC_OK; }
DRC_DEC_ERROR FDK_drcDec_SetParam(HANDLE_DRC_DECODER, const DRC_DEC_USERPARAM, const FIXP_DBL) {
    return DRC_DEC_OK;
}
LONG FDK_drcDec_GetParam(HANDLE_DRC_DECODER, const DRC_DEC_USERPARAM) { return 0; }
void FDK_drcDec_SetChannelGains(HANDLE_DRC_DECODER, const int, const int, FIXP_DBL *, FIXP_DBL *, const int) {}
DRC_DEC_ERROR FDK_drcDec_ReadUniDrcConfig(HANDLE_DRC_DECODER, HANDLE_FDK_BITSTREAM) { return DRC_DEC_OK; }
DRC_DEC_ERROR FDK_drcDec_ReadLoudnessInfoSet(HANDLE_DRC_DECODER, HANDLE_FDK_BITSTREAM) { return DRC_DEC_OK; }
DRC_DEC_ERROR FDK_drcDec_ReadLoudnessBox(HANDLE_DRC_DECODER, HANDLE_FDK_BITSTREAM) { return DRC_DEC_OK; }
DRC_DEC_ERROR FDK_drcDec_ReadDownmixInstructions_Box(HANDLE_DRC_DECODER, HANDLE_FDK_BITSTREAM) {
    return DRC_DEC_OK;
}
DRC_DEC_ERROR FDK_drcDec_ReadUniDrcInstructions_Box(HANDLE_DRC_DECODER, HANDLE_FDK_BITSTREAM) {
    return DRC_DEC_OK;
}
DRC_DEC_ERROR FDK_drcDec_ReadUniDrcCoefficients_Box(HANDLE_DRC_DECODER, HANDLE_FDK_BITSTREAM) {
    return DRC_DEC_OK;
}
DRC_DEC_ERROR FDK_drcDec_ReadUniDrcGain(HANDLE_DRC_DECODER, HANDLE_FDK_BITSTREAM) { return DRC_DEC_OK; }
DRC_DEC_ERROR FDK_drcDec_Preprocess(HANDLE_DRC_DECODER) { return DRC_DEC_OK; }
DRC_DEC_ERROR FDK_drcDec_ProcessTime(HANDLE_DRC_DECODER, const int, const DRC_DEC_LOCATION, const int,
                                     const int, const int, FIXP_DBL *, const int) {
    return DRC_DEC_OK;
}
DRC_DEC_ERROR FDK_drcDec_ApplyDownmix(HANDLE_DRC_DECODER, int *, int *, FIXP_DBL *, int *) {
    return DRC_DEC_OK;
}
DRC_DEC_ERROR FDK_drcDec_GetLibInfo(LIB_INFO *) { return DRC_DEC_OK; }

/* --- The limiter: aac_codec.c turns it off ------------------------------ */

TDLimiterPtr pcmLimiter_Create(unsigned int, unsigned int, FIXP_DBL, unsigned int, UINT) {
    static char nothing;
    return reinterpret_cast<TDLimiterPtr>(&nothing); /* null would mean no memory */
}
TDLIMITER_ERROR pcmLimiter_Destroy(TDLimiterPtr) { return TDLIMIT_OK; }
TDLIMITER_ERROR pcmLimiter_Reset(TDLimiterPtr) { return TDLIMIT_OK; }
TDLIMITER_ERROR pcmLimiter_SetNChannels(TDLimiterPtr, unsigned int) { return TDLIMIT_OK; }
TDLIMITER_ERROR pcmLimiter_SetSampleRate(TDLimiterPtr, UINT) { return TDLIMIT_OK; }
TDLIMITER_ERROR pcmLimiter_SetAttack(TDLimiterPtr, unsigned int) { return TDLIMIT_OK; }
TDLIMITER_ERROR pcmLimiter_SetRelease(TDLimiterPtr, unsigned int) { return TDLIMIT_OK; }
TDLIMITER_ERROR pcmLimiter_SetThreshold(TDLimiterPtr, FIXP_DBL) { return TDLIMIT_OK; }
TDLIMITER_ERROR pcmLimiter_GetLibInfo(LIB_INFO *) { return TDLIMIT_OK; }
unsigned int pcmLimiter_GetDelay(TDLimiterPtr) { return 0u; }
TDLIMITER_ERROR pcmLimiter_Apply(TDLimiterPtr, PCM_LIM *, INT_PCM *, FIXP_DBL *, const INT, const UINT) {
    return TDLIMIT_OK;
}
