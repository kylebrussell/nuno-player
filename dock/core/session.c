#include "session.h"

#include "fat_files.h"

#include <string.h>

#define STEP_MS        50u
#define DISC_CHECK_MS  500u
#define TELL_MS        500u
#define POWER_OFF_MS   700u    /* long enough for the player to notice */
#define CARD_WAIT_MS   30000u  /* then ask again: it may have been flat, or switched off */
#define EJECT_TRIES    10u     /* the card may still be saving */
#define DRIVE_BACK_MS  60000u  /* a drive that has not come back by then won't */
#define OTHER_STOPS    3u      /* that did not happen in a song */

static void set_mood(DockSession *session, DockMood mood, uint16_t permille) {
    const DockHost *host = session->host;
    bool weak = host->weak_power(host->context);
    DockView *view = &session->view;
    if (view->mood != mood && !((view->mood == MOOD_COPYING || view->mood == MOOD_REPAIRING) &&
                                (mood == MOOD_COPYING || mood == MOOD_REPAIRING))) {
        view->since = host->now_ms(host->context);
    }
    session->partly = session->partly && mood == MOOD_FAILED;
    view->mood = mood;
    view->permille = permille;
    view->player = session->player;
    view->weak_power = weak;
    host->show(host->context, view);
}

/* --- While copying ---------------------------------------------------- */

static uint32_t rip_now_ms(void *context) {
    const DockSession *session = context;
    return session->host->now_ms(session->host->context);
}

static bool rip_report(void *context, const RipStatus *status) {
    DockSession *session = context;
    const DockHost *host = session->host;
    if (host->button(host->context) != BUTTON_NONE) {
        session->stop = true;
    }
    /* Hold the ripper's last message until both flush and eject succeed, or
     * until it is clear that this was the last one. An already copied disc
     * skips the ripper's own finishing step. */
    if (status->stage >= RIP_STAGE_DONE) {
        if (session->told.stage != RIP_STAGE_FINISHING) {
            session->told = *status;
            session->told.stage = RIP_STAGE_FINISHING;
            session->told.message[0] = '\0';
            CardDrive_Tell(session->card, &session->told);
        }
        return !session->stop && host->player_here(host->context);
    }
    if (status->stage <= RIP_STAGE_FINISHING) {
        DockMood mood = status->stage == RIP_STAGE_IDENTIFYING ? MOOD_LOADING
                      : status->stage == RIP_STAGE_REPAIRING ? MOOD_REPAIRING : MOOD_COPYING;
        set_mood(session, mood, status->permille);
    }
    uint32_t now = host->now_ms(host->context);
    bool news = status->track != session->told.track ||
                (status->stage != session->told.stage && (status->stage >= RIP_STAGE_FINISHING || session->told.stage < RIP_STAGE_COPYING));
    if (news || now - session->told_at >= TELL_MS) {
        session->told_at = now;
        session->told = *status;
        CardDrive_Tell(session->card, status);
    }
    return !session->stop && host->player_here(host->context);
}

/* --- Player ----------------------------------------------------------- */

static void charge(DockSession *session, bool idle) {
    const DockHost *host = session->host;
    bool fast = idle && session->player && !host->weak_power(host->context);
    if (session->fast != fast) {
        host->player_fast_charge(host->context, fast);
        session->fast = fast;
    }
}

static void watch_player(DockSession *session) {
    const DockHost *host = session->host;
    bool here = host->player_here(host->context);
    if (here != session->player) {
        session->player = here;
        session->given_back = session->looked = session->word_left = false;
        host->player_power(host->context, here);
        session->asked_at = host->now_ms(host->context);
    }
    charge(session, true); /* the supply may have changed while docked */
}

/* The player keeps its card after we have ejected it, until it is plugged in anew. */
static void ask_for_card(DockSession *session) {
    const DockHost *host = session->host;
    host->player_power(host->context, false);
    host->wait(host->context, POWER_OFF_MS);
    watch_player(session);
    if (!session->player) {
        return;
    }
    host->player_power(host->context, true);
    session->given_back = false;
    session->asked_at = host->now_ms(host->context);
}

static bool give_back(DockSession *session, CardDrive *card, bool saved) {
    const DockHost *host = session->host;
    for (unsigned i = 0; i < EJECT_TRIES && host->player_here(host->context); i++) {
        if (CardDrive_Eject(card)) {
            session->given_back = true;
            break;
        }
        host->wait(host->context, 200u);
    }
    if (!host->player_here(host->context)) {
        return false; /* taken away, so a later session can resume */
    }
    if (saved && session->given_back) {
        return true;
    }
    session->result = RIP_CARD_FAILED;
    RipStatus error = { .magic = RIP_STATUS_MAGIC, .version = RIP_STATUS_VERSION, .stage = RIP_STAGE_FAILED };
    strcpy(error.message, session->given_back ? "Can't save the card. Hold to retry." : "Can't eject the card. Hold to retry.");
    CardDrive_Tell(card, &error);
    set_mood(session, MOOD_FAILED, 0u);
    return false;
}

static void look_for_update(DockSession *session) {
    if (!session->looked) {
        session->looked = true;
        session->host->update(session->host->context, &session->rip.files);
    }
}

/* --- CD drive --------------------------------------------------------- */

static void restart_drive(DockSession *session) {
    session->host->restart_cd_drive(session->host->context);
    session->starting = true;
}

/* If it does, whatever is found next may be another disc. Some drives cannot say that
 * their tray is open, so remember that we opened it. */
static void open_the_tray(DockSession *session, MmcDrive *drive) {
    if (Mmc_OpenTray(drive) == MMC_OK) {
        session->starting = session->open_tray = false;
    }
}

static void forget_stops(DockSession *session) {
    memset(&session->silences, 0, sizeof(session->silences));
    session->stops = 0u;
    session->waiting = false;
}

/* Both a silent command and a silent read elsewhere to clear the drive's
 * cache count against the smaller limit. Only the reader logs the latter. */
static bool too_many_stops(const DockSession *session) {
    unsigned in_songs = 0u;
    for (unsigned i = 0; i < session->silences.count; i++) {
        in_songs += session->silences.silence[i].track != READER_NO_TRACK;
    }
    return session->stops >= READER_SILENCES || session->stops >= in_songs + OTHER_STOPS;
}

/* For when the drive took the player's card along: it gets the message when it is back. */
static void leave_word(DockSession *session, RipResult result) {
    session->result = result;
    session->handled = true;
    session->again = session->waiting = false;
    session->told.magic = RIP_STATUS_MAGIC;
    session->told.version = RIP_STATUS_VERSION;
    session->told.stage = RIP_STAGE_FAILED;
    strcpy(session->told.message, RipResult_Text(result));
    session->word_left = true;
    set_mood(session, result == RIP_STOPPED ? MOOD_RESTING : MOOD_FAILED, 0u);
}

/* The drive fell silent while copying. On real hardware that resets the whole USB, so the
 * player's card is gone for a moment too, and nothing is wrong with it. */
static void drive_stopped(DockSession *session) {
    const DockHost *host = session->host;
    session->stops++;
    session->asked_at = host->now_ms(host->context); /* the card gets its usual time to appear */
    restart_drive(session);
    if (session->stop) {
        session->open_tray = true;
        leave_word(session, RIP_STOPPED);
    } else if (too_many_stops(session)) {
        leave_word(session, RIP_DRIVE_GONE);
    } else {
        if (!session->waiting) {
            session->waiting_since = host->now_ms(host->context);
        }
        session->waiting = true;
        set_mood(session, MOOD_LOADING, 0u);
    }
}

/* Until the drive has found its disc again. */
static void wait_for_drive(DockSession *session, CardDrive *card) {
    const DockHost *host = session->host;
    uint32_t now = host->now_ms(host->context);
    set_mood(session, MOOD_LOADING, 0u);
    if (card && now - session->told_at >= TELL_MS) {
        session->told_at = now;
        session->told.stage = RIP_STAGE_IDENTIFYING;
        session->told.message[0] = '\0';
        CardDrive_Tell(card, &session->told);
    }
}

/* --- Disc ------------------------------------------------------------- */

static void copy_disc(DockSession *session, MmcDrive *drive, CardDrive *card) {
    const DockHost *host = session->host;
    RipSettings settings;

    set_mood(session, MOOD_LOADING, 0u);
    if (!FatFiles_Mount(card, &session->rip.files)) {
        const RipStatus status = { .magic = RIP_STATUS_MAGIC, .version = RIP_STATUS_VERSION, .stage = RIP_STAGE_FAILED,
                                   .message = "Format the card as FAT32 or exFAT" };
        CardDrive_Tell(card, &status);
        (void)give_back(session, card, true);
        session->handled = true;
        session->result = RIP_CARD_FAILED;
        set_mood(session, MOOD_FAILED, 0u);
        return;
    }
    charge(session, false); /* the drive needs the power now */
    look_for_update(session);
    RipSettings_Load(&settings, &session->rip.files);
    session->rip.drive = drive;
    session->card = card;
    session->stop = session->waiting = false;
    memset(&session->told, 0, sizeof(session->told));
    session->result = Ripper_Run(&session->ripper, &session->rip, &settings, session->seen, session->again);
    session->again = session->again && !session->ripper.noted; /* it goes on from there, rather than starting over */
    bool saved = FatFiles_Unmount();
    session->card = NULL;
    if (session->result == RIP_DRIVE_GONE && host->player_here(host->context)) {
        drive_stopped(session);
        return;
    }
    bool released = give_back(session, card, saved);
    watch_player(session);
    if (session->result == RIP_DRIVE_GONE) {
        restart_drive(session);
    }
    if (!session->player) {
        set_mood(session, MOOD_NEEDS_PLAYER, 0u); /* taken away: carry on when it is back */
        return;
    }
    session->handled = true;
    session->again = false;
    if (!released) {
        return;
    }
    bool good = session->result == RIP_DONE || session->result == RIP_ALREADY_THERE;
    bool dirty = session->result == RIP_PARTLY || session->result == RIP_OLD_KEPT;
    CardDrive_Tell(card, &session->ripper.status);
    if (session->stop || ((good || dirty) && settings.eject)) {
        open_the_tray(session, drive);
    }
    set_mood(session, good ? MOOD_DONE : session->stop ? MOOD_RESTING : MOOD_FAILED, good ? 1000u : 0u);
    session->partly = dirty;
}

static void check_disc(DockSession *session, MmcDrive *drive) {
    const DockHost *host = session->host;
    uint32_t now = host->now_ms(host->context);
    if (now - session->disc_checked_at < DISC_CHECK_MS && drive) {
        return;
    }
    session->disc_checked_at = now;
    session->disc = drive ? Mmc_DiscState(drive) : DISC_NONE;
    /* Only during a restart do we need to tell "empty" from "open".
     * A drive can stop answering this question even after we gave up
     * on copying. Restart it once and use the dock's eject button. */
    bool tray_timeout = false;
    if (drive && session->starting && session->disc == DISC_NONE && !session->tray_query_failed) {
        session->disc = Mmc_TrayState(drive);
        tray_timeout = session->disc == DISC_DRIVE_GONE;
        session->tray_query_failed = tray_timeout;
    }
    if (session->waiting && session->starting && session->disc != DISC_TRAY_OPEN &&
        host->now_ms(host->context) - session->waiting_since >= DRIVE_BACK_MS) {
        leave_word(session, RIP_DRIVE_GONE);
    }
    if (session->disc == DISC_DRIVE_GONE) {
        if (session->waiting) {
            drive_stopped(session); /* the same recovery, with the same deadline */
        } else if (tray_timeout || !session->handled || session->result != RIP_DRIVE_GONE) {
            restart_drive(session);
        }
        session->disc = DISC_NONE;
        return;
    }
    /* While spinning up, even "no disc" can change back to "loading".
     * Preserve the retry limits and any terminal result until the drive
     * finds the disc or we see the tray open. */
    if (!drive || (session->starting && session->disc != DISC_READY && session->disc != DISC_TRAY_OPEN)) {
        return;
    }
    session->starting = false;
    if (session->disc == DISC_NONE || session->disc == DISC_TRAY_OPEN) {
        session->handled = session->again = session->open_tray = false;
        forget_stops(session);
    }
}

void Dock_Init(DockSession *session, const DockHost *host, uint32_t *seen) {
    memset(session, 0, sizeof(*session));
    session->host = host;
    session->seen = seen;
    session->disc = DISC_NONE;
    session->rip.context = session;
    session->rip.now_ms = rip_now_ms;
    session->rip.report = rip_report;
    session->rip.silences = &session->silences;
    session->disc_checked_at = host->now_ms(host->context) - DISC_CHECK_MS;
}

void Dock_Step(DockSession *session) {
    const DockHost *host = session->host;
    host->wait(host->context, STEP_MS);
    watch_player(session);
    MmcDrive *drive = host->cd_drive(host->context);
    check_disc(session, drive);

    DockButton button = host->button(host->context);
    if (button == BUTTON_HOLD && session->disc == DISC_READY) {
        session->handled = false;
        session->again = true;
        forget_stops(session);
    } else if (button == BUTTON_PRESS && session->waiting) {
        session->open_tray = true;
        leave_word(session, RIP_STOPPED);
    } else if (button == BUTTON_PRESS && drive) {
        open_the_tray(session, drive);
    }
    if (session->open_tray && drive && session->disc != DISC_LOADING && session->disc != DISC_NONE) {
        session->open_tray = false; /* consume the queued press only once the drive can eject */
        open_the_tray(session, drive);
    }

    CardDrive *card = session->player && !session->given_back ? host->card(host->context) : NULL;
    if (session->waiting && session->disc != DISC_READY) {
        wait_for_drive(session, card);
    } else if (session->disc == DISC_LOADING && !session->handled) {
        set_mood(session, MOOD_LOADING, 0u);
    } else if (session->disc == DISC_READY && !session->handled) {
        if (!session->player) {
            set_mood(session, MOOD_NEEDS_PLAYER, 0u);
        } else if (card) {
            copy_disc(session, drive, card);
        } else {
            set_mood(session, MOOD_LOADING, 0u);
            if (session->given_back || host->now_ms(host->context) - session->asked_at > CARD_WAIT_MS) {
                ask_for_card(session);
            }
        }
    } else {
        if (card) { /* nothing to do for it: let it be used while it charges */
            bool saved = true;
            if (!session->looked && FatFiles_Mount(card, &session->rip.files)) {
                look_for_update(session);
                saved = FatFiles_Unmount();
            }
            if (!give_back(session, card, saved)) {
                return;
            }
            if (session->word_left) {
                session->word_left = false;
                CardDrive_Tell(card, &session->told);
            }
        }
        if (session->disc == DISC_UNREADABLE) {
            set_mood(session, MOOD_FAILED, 0u);
        } else if (session->view.mood != MOOD_DONE && !(session->view.mood == MOOD_FAILED && (session->handled || (session->partly && session->player)))) {
            set_mood(session, MOOD_RESTING, 0u);
        } else {
            set_mood(session, session->view.mood, session->view.permille); /* the player or power may have changed */
        }
    }
}
