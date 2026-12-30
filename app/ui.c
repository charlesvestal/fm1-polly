/* SPDX-License-Identifier: GPL-3.0-only */
/* Polly's input: the controls (the spec's Buttons and Keys tables), the songs and patterns into the arranger, saving,
 * the lights. Part of the unity build (after pages.c, which holds the shared state and the drawing); the host
 * simulator includes it too.
 *
 *   PLAY            start / stop (Song: from the Song page's section, else section 1)
 *   REC             on its release: what the keys play here (chords into the progression on Home / Progression, the
 *                   instrument on Band / Sound, the sections on Song); held for its card, nothing
 *   SEL tap         the screen as a list (SELECT moves, ALGORITHM changes, SEL does an action, HOME goes back);
 *                   a question: SEL yes, HOME no
 *   a button held alone 1 s: its help card (letting go does nothing)
 *   HOME held       the shortcuts on screen (after HOME_HOLD_MS):
 *     + white key 1..16   progression Pn goes round (from the next bar while playing); the one playing again: follow
 *     + black key 1..5    Intro, Groove A, Groove B, Fill (AB from Groove A, BA from Groove B), Ending, from the next bar
 *     + SELECT            the song's tempo
 *     + PRESETS           the song (while playing: after the stop)
 *     + REC / + PLAY      undo / redo (the journal: below)
 *   HOME: KNOB 1 the style, 2 the tempo, 3 TRANSPOSE (the song's), 4 PROG ("follow", P1..P16; "Song" in a song);
 *   HOME on Home: Song (HOME again: Home); SELECT there: Song's two pages (the sections, a section's transpose)
 *   (a page button: always its first page; SELECT, and only SELECT, turns the pages)
 *   ARP Progression (x2), SEQ Band (x2: the groove's notes; its length; SEQ again: Notes, the note editor, editor.c),
 *   EDIT Sound (x2), LFO Mixer (x2), FX Effects,
 *   ENV Style (x2), GLO Setup (x2); the tag's dots: which of a button's pages
 *   the keys        by the page (key_role): chords (Home, Progression), the selected instrument (Band, Sound), the
 *                   instrument (Mixer's black keys), nothing (Effects, Style, Setup)
 *   SAVE            saves (lit: something to save); held + white key n: copy here (Home, Progression: the progression
 *                   to Pn; Band: the groove to memory n)                OCT- / OCT+   the keys' octave (Progression: the cursor)
 *   SELECT          the button's next / previous page      ALGORITHM   the instrument (D1..C4, the melodies M1, M2)
 *   PRESETS         per page
 * MIDI in (USB, TRS) plays all 16 channels; its clock drives the arranger. */
#include "journal.c"                            /* undo and redo (HOME + REC, HOME + PLAY) */
static void ne_key(int note);                   /* Notes, the note editor (editor.c, included below) */
static void ne_key_up(void);
static void ne_knob(int kn, int32_t e);
static void ne_delete(void);

/* the screen reader (announce.c; fm1-reader): a message is sent as it is said (speak(), below, leaves that frame be) */
static uint8_t sp_said;                         /* a message went to the reader this frame */
static uint32_t sp_in_t;                        /* the last input (a button, a key, an encoder): a value changing within
                                                 * SP_IN_MS of it is the answer to it, and said */
static void sp_msg(const char *a, const char *b, uint32_t flags);
static void say_as(const char *a, const char *b, uint32_t flags);
static void sp_chord_keys(const uint8_t *n, int cnt);
static void sp_section_added(int r);
static void speak(void);
static void say(const char *a, const char *b) { say_as(a, b, ANN_NOW); }
static void say_as(const char *a, const char *b, uint32_t flags)
{
    uint32_t i;
    sp_msg(a, b, flags);                         /* (before the copies: a caller's buffer may be upcased below) */
    for (i = 0; i < 23u && a && a[i]; i++)
        ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 23u && b && b[i]; i++)
        ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    upcase(ui.msg[0]);                           /* messages are upper case, whole (LOOP L1 POP), as the tags and the
                                                  * footer; titles (the header's page, a loop's name on its screen) mixed */
    upcase(ui.msg[1]);
    ui.msg_until = plat_ms() + 1300u;
    ui.msg_no = 0;
    {   /* the icon: done (a check) for what was done, undo / redo their arrows, else "i" */
        static const char *const DONE[] = {"SAVED", "COPIED", "CLEARED", "DELETED", "INSERTED", "REMOVED", "QUANTISED",
                                           "FACTORY RESET", "NEW PROGRESSION", "BACK TO", "PLAYS AS WRITTEN", "CHORD CLEARED",
                                           "GROOVES KEPT"};
        const char *m = ui.msg[0];
        ui.msg_kind = AL_INFO;
        if (m[0] == 'U' && m[1] == 'N' && m[2] == 'D' && m[3] == 'O')
            ui.msg_kind = AL_UNDO;
        else if (m[0] == 'R' && m[1] == 'E' && m[2] == 'D' && m[3] == 'O')
            ui.msg_kind = AL_REDO;
        else
            for (uint32_t k = 0; k < sizeof DONE / sizeof DONE[0]; k++) {
                const char *p = DONE[k], *q = m;
                while (*p && *p == *q)
                    p++, q++;
                if (!*p) {
                    ui.msg_kind = AL_DONE;
                    break;
                }
            }
    }
    ui.msg_first = 0;
#if defined(PLAT_HOST) && !defined(PLAT_WEB)        /* the simulator: a message the header cuts is a bug */
    if (8 + text_w(&FONT_B, ui.msg[0]) + 8 + text_w(&FONT_B, ui.msg[1]) > 232) {
        printf("  FAIL message too wide for the header: %s %s\n", ui.msg[0], ui.msg[1]);
        msg_too_wide++;
    }
#endif
}
/* a refusal (what was asked could not be done, and why): its own look in the header, a little longer */
static void say_no(const char *a, const char *b)
{
    say_as(a, b, ANN_NOW | ANN_KEEP);            /* (a reader hears it whole: what follows does not cut it off) */
    ui.msg_no = 1;
    ui.msg_until = plat_ms() + 2000u;
}
void ui_say(const char *a, const char *b) { say(a, b); }
/* NO FREE SLOT (or pattern): said, and for a while SEL opens SLOTS (the footer says so) */
static void say_noslot(const char *a, const char *b)
{
    say_no(a, b);
    ui.slots_until = ui.msg_until + 3000u;
}

static void mark_dirty(void)
{
    app.dirty = 1;
    app.chg++;
    ui.act_t = plat_ms();
}
int ui_dirty(void) { return unsaved(); }

#ifdef PLAT_HOST
#define accel_off plat_host_exact      /* the host simulator's "spin": exact steps */
#else
static const uint8_t accel_off = 0;
#endif
static int32_t accel(int role, int32_t s)
{
    uint32_t now = plat_ms(), dt = now - ui.enc_t[role], a = (uint32_t)(s < 0 ? -s : s), m;
    ui.enc_t[role] = now;
    if (!a || accel_off)
        return s;
    if (a > 1)
        dt /= a;
    m = dt < 15u ? 6u : dt < 30u ? 4u : dt < 60u ? 2u : 1u;
    return s * (int32_t)m;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* the keys: 0 = F3; the white and the black ones in order */
static const uint8_t WHITE_K[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static const uint8_t BLACK_K[11] = {1, 3, 5, 8, 10, 13, 15, 17, 20, 22, 25};
static int ordinal(const uint8_t *t, int n, int k)
{
    for (int i = 0; i < n; i++)
        if (t[i] == k)
            return i;
    return -1;
}
static int key_note(int k)
{
    int n = 53 + k + 12 * proj.oct;
    return n < 0 ? 0 : n > 127 ? 127 : n;
}

/* ------------------------------------------------- songs and patterns --- */
static void slot_cache(int s, const pattern_t *p)
{
    for (int t = 0; t < ARR_TRACKS; t++)
        app.trk[s][t] = p->trk[t];
    memcpy(app.hdr[s].name, p->name, sizeof p->name);
    app.hdr[s].bars = p->bars;
    app.hdr[s].beats = p->beats;
    app.gen++;
}
/* the slot whose pattern the pages show and edit: the section playing (recording goes there too) */
static int eslot(void) { return sect_slot(arr_sect); }
/* changed since loaded or saved. A slot playing a style's section has nothing to save into: it gets a user
 * pattern of its own at its first change (slot_own); with none free, its changes play until another pattern
 * is picked (SAVE + a white key on SEQ keeps them in a user pattern) */
static int slot_unsaved(int s)
{
    return songs.song[proj.song].style[s] < ARR_USER_PATTERNS &&
           (arr_dirty[s] != app.saved[s] || app.edited[s] || (app.edit_pend >> s & 1u));
}

/* edits: into the app's copy at once (the screen), into the arranger at most every EDIT_MS (a store re-sends
 * the pattern's sounds): copy the slot, put the app's settings in, store; refused when it was recorded into
 * meanwhile: again */
#define EDIT_MS 50u
static int slot_own(int s);
static void edited(int s)
{
    slot_own(s);                                 /* a style's section: a user pattern of its own first */
    if (!app.edit_pend)
        app.edit_t = plat_ms();
    app.edit_pend |= (uint8_t)(1u << s);
    app.take_t[s] = plat_ms();
    app.chg++;
    app.gen++;
    ui.act_t = plat_ms();
}
static void edit_apply(int s, pattern_t *p)
{
    for (int t = 0; t < ARR_TRACKS; t++) {
        uint16_t f = p->trk[t].first, c = p->trk[t].count;
        p->trk[t] = app.trk[s][t];
        p->trk[t].first = f;
        p->trk[t].count = c;
    }
    memcpy(p->name, app.hdr[s].name, sizeof p->name);
    p->bars = app.hdr[s].bars;
    p->beats = app.hdr[s].beats;
}
static void edits_flush(void)
{
    for (int s = 0; s < ARR_NSECT; s++) {
        if (!(app.edit_pend >> s & 1u))
            continue;
        for (int tries = 0; tries < 8; tries++) {
            uint16_t d = arr_pattern_copy(s, &scratch);
            edit_apply(s, &scratch);
            if (arr_store_pattern(s, &scratch, d)) {
                app.edit_pend &= (uint8_t)~(1u << s);
                app.edited[s] = 1;
                app.gen++;
                break;
            }
        }
    }
}

/* ================================================================ undo === */
/* HOME + REC undoes, HOME + PLAY redoes (journal.c): the song's settings and rows, its loops, its lead notes, and the
 * patterns the song plays as the app stores them. A step is what changed before a pause (UNDO_QUIET ms with nothing
 * touched or held), a lead take or a chord / row take (REC on while playing), or a pass of a pattern track's
 * recording. Kept in RAM only (the pool), from the song's load: a song change (or a power-off) starts it again.
 * Regions: the song (its song_t), its loops (sloops.loop), its lead notes (leads, up to the sounds' copy), and one
 * pattern: the slot touched last (uj_pat_touch, before any change of it: slot_own, slot_style), its before-image kept
 * in uj_pat and compared with a copy (scratch) at each commit. Not covered: the tempo turned while playing, the
 * project's settings (the Setup page, the master FX, the keys' octave and track) */
#define UNDO_QUIET 1000u
enum { UR_SONG, UR_LOOPS, UR_LEADS, UR_PAT };
static uj_t uj PLAT_POOL;
static song_t uj_song PLAT_POOL;                   /* the shadows: the song, its loops, its lead notes, one pattern */
static loop_t uj_loops[ARR_LOOPS] PLAT_POOL;
static uint8_t uj_leads[__builtin_offsetof(leads_t, trk)] PLAT_POOL;
static pattern_t uj_pat PLAT_POOL;
static struct {
    int8_t slot;                                 /* the slot uj_pat follows, -1 none */
    uint8_t passing;                             /* a pattern track recording while playing: its passes counted */
    uint16_t pass;
    char hint[UJ_LABEL + 1];                     /* what the app says the step is ("CLEAR LOOP"): its first */
} ujs;

static void undo_hint(const char *t)            /* the step's name, if it has none yet */
{
    int i;
    if (ujs.hint[0])
        return;
    for (i = 0; i < UJ_LABEL && t[i]; i++)
        ujs.hint[i] = t[i];
    ujs.hint[i] = 0;
}
/* the history from here (the song as it is now): at the start, a song change, the bank written */
static void undo_reset(void)
{
    uj_region(&uj, UR_SONG, csong(), &uj_song, sizeof uj_song);
    uj_region(&uj, UR_LOOPS, sloops.loop, uj_loops, sizeof uj_loops);
    uj_region(&uj, UR_LEADS, &leads, uj_leads, sizeof uj_leads);
    uj_region(&uj, UR_PAT, 0, &uj_pat, sizeof uj_pat);
    for (int r = 0; r < UR_PAT; r++)
        uj_resync(&uj, r);
    uj_clear(&uj);
    ujs.slot = -1;
    ujs.hint[0] = 0;
    ui.row_marks = 0;                            /* (the sections marked to go: the song's before, not kept) */
    ui.marks_asked = 0;
}
/* the shadows brought to what is there, the history kept: after a save (a lead part's header written, a shared
 * pattern stored into the slots playing it) */
static void undo_sync(void)
{
    for (int r = 0; r < UR_PAT; r++)
        uj_resync(&uj, r);
    if (ujs.slot >= 0)
        arr_pattern_copy(ujs.slot, &uj_pat);
}
/* the changes since the last step, as a step. The pattern followed is compared as it is in the engine (a copy in
 * scratch: callers hold nothing there); when another pattern took its slot meanwhile (a style picked, a user
 * pattern loaded) that is no edit of it (the song's style[] is, and undo loads the pattern again), except the first
 * change of a style's section (copy-on-write: the user pattern starts as the section, its changes are kept) */
static void undo_commit(void)
{
    int s = ujs.slot;
    uj.r[UR_PAT].live = 0;
    if (s >= 0) {
        uint16_t was = uj_song.style[s], now = csong()->style[s];
        arr_pattern_copy(s, &scratch);
        if (was != now && !(was >= ARR_USER_PATTERNS && now < ARR_USER_PATTERNS))
            memcpy(&uj_pat, &scratch, sizeof uj_pat);
        else {
            uj.r[UR_PAT].live = (uint8_t *)&scratch;
            uj.r[UR_PAT].aux = (uint8_t)s;
        }
    }
    if (arr_playing) {                           /* the tempo turned while playing: not a step */
        uj_song.tempo = csong()->tempo;
        uj_song.flags = csong()->flags;
    }
    uj_commit(&uj, ujs.hint);
    uj.r[UR_PAT].live = 0;
    ujs.hint[0] = 0;
}
/* slot s's pattern is about to change: followed from here (another slot followed: its changes a step first) */
static void uj_pat_touch(int s)
{
    if (s < 0 || s >= ARR_NSECT || ujs.slot == s)
        return;
    if (ujs.slot >= 0)
        undo_commit();
    arr_pattern_copy(s, &uj_pat);
    ujs.slot = (int8_t)s;
}

/* QY70 bank style b decoded in a qbuf: the one holding it, else the one no slot plays (decoded now: some ms, the
 * render plays on meanwhile); -1: no bank, a damaged record (said), or no buffer free (a song plays one bank style:
 * never) */
static int bank_get(int b)
{
    int i, free_ = -1, rc;
    for (i = 0; i < 2; i++)
        if (qbuf[i].index == b && b >= 0)
            return i;
    for (i = 1; i >= 0; i--) {
        int used = 0;
        for (int s = 0; s < ARR_NSECT; s++)
            used |= app.slot_buf[s] == i;
        if (!used)
            free_ = i;
    }
    if (b < 0 || b >= qb_count()) {
        say("QY70 STYLE", qb_count() ? "not in the bank" : "no bank installed");
        return -1;
    }
    if (free_ < 0)
        return -1;
    qbuf[free_].index = -1;
    if ((rc = qb_decode(b, &qbuf[free_])) != 0) {
        say_no("QY70 STYLE", rc == QB_E_CRC || rc == QB_E_READ ? "DAMAGED" : "NOT READ");
        qbuf[free_].index = -1;
        return -1;
    }
    return free_;
}
/* the song's mutes to the engine (only the tracks that changed: the command queue is short). In SONG the rows'
 * mutes play (the engine's): the song's are sent again when MODE leaves it (mode_set) */
static void mutes_apply(void)
{
    if (app.mode == ARR_SONG)
        return;
    uint8_t m = songs.song[proj.song].mute, d = m ^ app.mute_sent;
    for (int t = 0; t < ARR_TRACKS; t++)
        if (d >> t & 1u)
            arr_track_mute(t, m >> t & 1u);
    app.mute_sent = m;
}
/* a pattern's own mutes (saved before mutes were the song's) become the song's, and leave the pattern: 1 = some
 * did (a user pattern is then saved without them) */
static int mute_fold(pattern_t *p)
{
    int n = 0;
    for (int t = 0; t < ARR_TRACKS; t++)
        if (p->trk[t].mute) {
            p->trk[t].mute = 0;
            songs.song[proj.song].mute |= (uint8_t)(1u << t);
            n = 1;
        }
    if (n) {
        app.songs_dirty = 1;
        app.chg++;
        mutes_apply();
    }
    return n;
}
/* slot s (Intro, Main A, Main B, Fill AB, Fill BA, Ending) gets pattern `style`: a user pattern, a factory style's
 * (ARR_FACTORY0..: copied out of flash), a QY70 bank style's section (played from its decoded phrases), or an empty
 * one when it has none */
static void slot_load(int s, int style)
{
    int folded;
    if (style >= ARR_BANK0) {
        int b = (style - ARR_BANK0) / ARR_NSECT, k = (style - ARR_BANK0) % ARR_NSECT, i = bank_get(b);
        if (i >= 0) {
            arr_bank_pattern(&qbuf[i], k, &scratch);
            mute_fold(&scratch);
            arr_load_bank(s, &qbuf[i], k, &scratch);
            app.slot_buf[s] = (int8_t)i;
            slot_cache(s, &scratch);
            app.saved[s] = arr_dirty[s];
            app.edited[s] = 0;
            app.edit_pend &= (uint8_t)~(1u << s);
            return;
        }
        pattern_empty(&scratch);
    } else if (style < ARR_USER_PATTERNS ? project_pattern_load(style, &scratch) != 0
                                         : arr_factory_pattern(style, &scratch) != 0)
        pattern_empty(&scratch);
    folded = mute_fold(&scratch);
    arr_load_pattern(s, &scratch);
    app.slot_buf[s] = -1;
    slot_cache(s, &scratch);
    app.saved[s] = arr_dirty[s];
    app.edited[s] = (uint8_t)(folded && style < ARR_USER_PATTERNS);   /* saved again, its mutes moved out */
    app.edit_pend &= (uint8_t)~(1u << s);
}
/* ---- the shared slots (user patterns, lead parts, the songs' loops: project.c) */
/* the slots the song's lead parts and loops hold or have taken (not saved into yet): no pattern takes them */
static uint32_t slots_reserved(void)
{
    uint32_t m = 0;
    for (int k = 0; k < LEAD_PARTS; k++)
        if (app.lslot[k] >= 0 && app.lslot[k] < ARR_USER_PATTERNS)
            m |= 1u << app.lslot[k];
    if (app.lpslot >= 0 && app.lpslot < ARR_USER_PATTERNS)
        m |= 1u << app.lpslot;
    return m;
}
/* slot p holds lead notes or a song's loops (any song's, or the song's taken): never a pattern's */
static int slot_held(int p) { return (slots_reserved() >> p & 1u) || project_slot_held(p); }
/* a slot holding nothing: never saved, or saved without notes (a pattern looked at in scratch), not the song's own */
static int pattern_blank(int p) { return !(slots_reserved() >> p & 1u) && project_slot_blank(p, &scratch); }
/* the slot the copy-on-write (and a lead part) takes: one no song plays and that holds nothing (a pattern or a lead
 * part with notes is never taken, played or not); -1 none */
static int pattern_free(void) { return project_slot_free(&songs, slots_reserved(), &scratch); }
/* copy-on-write: before slot s's pattern is changed (recorded into, edited, erased, cleared), a slot playing a
 * style's section gets a user pattern of its own: the first free one (pattern_free) takes the section as it
 * plays now, saved at the next save (or autosave). 0: the slot plays a user pattern; -1: none free (the change
 * plays, unsaved, until another pattern is picked) */
static int slot_own(int s)
{
    song_t *g = &songs.song[proj.song];
    int p;
    char t[16];
    uj_pat_touch(s);                             /* (undo: the pattern as it was) */
    if (app.slot_buf[s] >= 0) {                  /* a QY70 section: a pattern of its notes (up to 600) from here */
        arr_pattern_copy(s, &scratch);
        arr_load_pattern(s, &scratch);
        app.slot_buf[s] = -1;
    }
    if (g->style[s] < ARR_USER_PATTERNS)
        return 0;
    if ((p = pattern_free()) < 0) {
        say_noslot("MEMORY FULL", "NOT KEPT");   /* (MEMORY: a place freed, the change is kept then: slots_retry) */
        return -1;
    }
    g->style[s] = (uint16_t)p;
    app.edited[s] = 1;                           /* saved, changed or not: the song plays it now */
    app.songs_dirty = 1;
    app.chg++;
    app.gen++;
    cat_s(t, SECT_NAME[s + 1]);                  /* "EDITING A COPY GROOVE A": a user pattern ("(edited)" on screen;
                                                  * its number never) */
    say("EDITING A COPY", upcase(t));
    return 0;
}
/* ---- the lead tracks' notes (leads): the song's, loaded with it, written as the engine hands recorded notes over,
 * saved at rest with the rest (save_all: only the parts changed) */
/* every write into leads (the engine reads it): held off, done, gen counted */
static void lead_write(int on)
{
    if (on) {
        arr_edit(1);
        return;
    }
    leads.gen++;
    arr_edit(0);
    app.chg++;
    ui.act_t = plat_ms();
}
/* the parts a change from index i touched (the notes before and after) to save */
static void lead_changed(int i, int before)
{
    app.ldirty |= (uint8_t)leads_parts_from(i, before, leads.n);
}
/* the song's leads' sounds (song_t.lead) to the engine's copy: after they are edited, and at a load */
static void lead_sounds_sync(void)
{
    arr_edit(1);
    memcpy(leads.trk, csong()->lead, sizeof leads.trk);
    leads.gen++;
    arr_edit(0);
}
/* the selected song's lead parts from their slots (a song picked: its unsaved changes were saved first) */
static void leads_load(void)
{
    int rc;
    arr_edit(1);
    rc = project_leads_load(proj.song, &leads, app.lslot);
    memcpy(leads.trk, csong()->lead, sizeof leads.trk);
    leads.gen++;
    arr_edit(0);
    app.ldirty = (uint8_t)(rc == 1 ? (1u << LEAD_PARTS) - 1u : 0u);   /* put right (leads_fix): saved so */
}
/* a note into the song's leads (a recorded one, arr_lead_take; a copied one): the same note at the same place
 * replaces; a part fills, the next takes a free slot; none: LEAD FULL (NO FREE SLOT for the first), -1 */
static int lead_put(const lead_ev_t *e)
{
    int at, rc, before = leads.n;
    for (;;) {
        int room = (app.lslot[0] >= 0) * LEAD_PART_NOTES + (app.lslot[1] >= 0) * LEAD_PART_NOTES, k, p;
        lead_write(1);
        rc = leads_insert(&leads, e, room, &at);
        lead_write(0);
        if (rc >= 0)
            break;
        k = app.lslot[0] < 0 ? 0 : 1;            /* full: the next part, in a slot of its own */
        if (room >= LEAD_MAX || (p = pattern_free()) < 0) {
            say_noslot(k ? "MELODY FULL" : "MEMORY FULL", k ? "NOTES NOT KEPT" : "MELODY NOT KEPT");
            return -1;
        }
        app.lslot[k] = (int8_t)p;
    }
    if (rc == 0)
        app.ldirty |= (uint8_t)(at < LEAD_PART_NOTES ? 1u : 2u);
    else
        lead_changed(at, before);
    return 0;
}
static void lead_add(const arr_lnote_t *n)
{
    lead_ev_t e;
    lead_set(&e, n->row, n->pos, n->len, n->note, n->vel, n->trk, n->root);
    undo_hint(n->trk ? "TAKE M2" : "TAKE M1");
    lead_put(&e);
}
static void leads_poll(void)                     /* the notes the engine recorded (ui_frame) */
{
    arr_lnote_t n;
    while (arr_lead_take(&n))
        lead_add(&n);
}
/* ---- the song's loops (sloops): its own 16, loaded with it, saved at rest when they changed: packed into the songs
 * object (songs.prog, the four songs' pool: no place of memory); a slot of their own only when they do not fit it */
static uint32_t loops_sum(void)                  /* FNV-1a over the 16 loops: did they change since loaded or saved */
{
    const uint8_t *b = (const uint8_t *)sloops.loop;
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < sizeof sloops.loop; i++)
        h = (h ^ b[i]) * 16777619u;
    return h;
}
static void loops_load(void)                     /* the selected song's (its changes were saved first) */
{
    arr_edit(1);
    project_loops_load(&songs, proj.song, &sloops, &app.lpslot);
    for (int i = 0; i < ARR_LOOPS; i++)         /* saved before progressions: an empty one named "Loop 9" is "Prog 9"
                                                  * now (the default, so the defaults still take no memory) */
        if (loop_name_is(&sloops.loop[i], i, "Loop"))
            loop_set_name_preset(&sloops.loop[i], i, NLOOP_NAMES);
    arr_edit(0);
    app.lpsum = loops_sum();
    app.lpdirty = 0;
}
/* the loops changed and do not fit the songs' pool (rare: ~170 chord changes in the song, less the other songs'): a
 * slot for them, if they have none (MEMORY FULL: they play, not kept). 0: they have one (or need none) */
static int loops_slot_take(void)
{
    int p;
    if (app.lpslot >= 0 || project_loops_fit(&songs, proj.song, sloops.loop))
        return 0;
    if ((p = pattern_free()) < 0) {
        say_noslot("MEMORY FULL", "PROGS NOT KEPT");
        app.lpsum = loops_sum();                 /* (said once: again at their next change) */
        return -1;
    }
    app.lpslot = (int8_t)p;
    return 0;
}
/* save_all's part, before the songs are saved: the loops, when they changed, packed into the songs (songs_dirty: saved
 * next), or written into their slot (before the songs that say so). A song's loops that do not fit, with no slot free,
 * are not kept (said), never a failed save (a song change would be refused) */
static int loops_save(void)
{
    uint32_t sum = loops_sum();
    if (sum == app.lpsum) {
        app.lpdirty = 0;
        return 0;
    }
    if (loops_slot_take() != 0) {
        app.lpdirty = 0;
        return 0;
    }
    if (project_loops_store(&songs, proj.song, &sloops, &app.lpslot) < 0)
        return -1;
    app.songs_dirty = 1;
    app.lpsum = sum;
    app.lpdirty = 0;
    return 0;
}
/* after the songs were saved: a slot the song's loops had (or took meanwhile) and no longer need, let go (the songs
 * saved say they are packed: only now, so a power cut between the two writes never loses them) */
static void loops_settle(void)
{
    if (app.lpslot >= 0 && songs.plen[proj.song] != ARR_PLEN_SLOT && project_loops_tidy(&songs) == 0)
        app.lpslot = -1;
}

/* MODE: FREE (the keys' chords only), LOOP (app.loop goes round), SONG (the song's rows: from app.row stopped,
 * else from row 1 at the next bar line). Leaving SONG, the song's FREE / LOOP mutes are all sent again (a row's
 * or a hand mute may be sounding) */
static void chord_rec_stop(void);
/* app.loop changes here only: another loop, its cursor at beat 0, STEP a bar again, no chord entry carried over */
static void app_loop_set(int i)
{
    app.picked = 1;
    if (i == app.loop)
        return;
    app.loop = (uint8_t)(i % ARR_LOOPS);
    app.cbeat = 0;
    app.cstep = 2;
    ui.centry = -1;
}
static void mode_set(int m)
{
    song_t *g = csong();
    if (m != app.mode)
        chord_rec_stop();                        /* writing chords was for the mode before (REC's own changes: off) */
    if (m != ARR_SONG)
        ui.song_rec = 0;                         /* (REC on SONG writes the song's rows: in SONG only) */
    if (m == ARR_SONG && m != app.mode)
        ui.row_follow = 1;                       /* SONG's cursor follows the song as it plays */
    if (arr_playing && m != ARR_FREE) {          /* LOOP / SONG start at the next bar line: until then the loop playing */
        uint32_t nb, tk;                         /* is not the one asked for (chord_played writes nothing in time) */
        do {
            nb = arr_beats;
            tk = arr_beat_tick;
        } while (nb != arr_beats || tk != arr_beat_tick);
        ui.mode_at = nb - tk / ARR_PPQ + (uint32_t)clampi(app.hdr[eslot()].beats, 1, 7);
        ui.mode_wait = 1;
    }
    app.mode = (uint8_t)m;
    if (m == ARR_LOOP)
        arr_mode_loop(app.loop);
    else if (m == ARR_SONG)
        arr_mode_song(g, arr_playing ? 0 : app.row);
    else
        arr_mode_free();
    if (m != ARR_SONG) {
        app.mute_sent = (uint8_t)~g->mute;
        mutes_apply();
    }
}
/* the selected song: its six patterns into the slots, its tempo and TRANSPOSE, its mutes, MODE again on it */
static int one_bank_style(song_t *g, int b);
static void song_load(void)
{
    song_t *sg = &songs.song[proj.song];
    for (int s = 0; s < ARR_NSECT; s++)          /* one QY70 style a song: its first's */
        if (sg->style[s] >= ARR_BANK0) {
            if (one_bank_style(sg, (sg->style[s] - ARR_BANK0) / ARR_NSECT))
                app.songs_dirty = 1;
            break;
        }
    for (int s = 0; s < ARR_NSECT; s++)
        slot_load(s, sg->style[s]);
    arr_set_tempo(sg->tempo);
    arr_set_transpose(sg->transpose);
    if (app.row >= ARR_ROWS)
        app.row = 0;
    mode_set(app.mode);                          /* (FREE / LOOP: the song's mutes sent) */
}
/* the takes: when each slot was last recorded into (or erased), so a save knows the newest */
static void watch_takes(void)
{
    for (int s = 0; s < ARR_NSECT; s++) {
        uint16_t d = arr_dirty[s];
        if (d != app.seen[s]) {
            app.seen[s] = d;
            app.take_t[s] = plat_ms();
            app.chg++;
            app.gen++;
        }
    }
}
/* what changed: the project, the songs, and each user pattern recorded into or edited since it was loaded or
 * saved. Slots sharing a user pattern (a song may choose that) get the saved pattern too, by
 * arr_store_pattern (refused while they are recorded into: then they stay unsaved); when two of them were
 * changed, the newest change is kept and the screen says so. */
static int save_all_now(void)
{
    const song_t *sg = &songs.song[proj.song];
    uint32_t done = 0;
    int rc = 0;
    edits_flush();
    watch_takes();
    if (app.dirty) {
        if (project_save() == 0)
            app.dirty = 0;
        else
            rc = -1;
    }
    if (app.lpdirty && loops_save() != 0)        /* the song's loops: packed into the songs (or their slot), first */
        rc = -1;
    if (app.songs_dirty) {
        if (project_songs_save(&songs) == 0) {
            app.songs_dirty = 0;
            loops_settle();                      /* (a slot they no longer need let go) */
        } else
            rc = -1;
    }
    if (app.ldirty) {                            /* the lead parts changed (a part emptied: its slot let go) */
        if (project_leads_save(proj.song, &leads, app.lslot, app.ldirty) == 0)
            app.ldirty = 0;
        else
            rc = -1;
    }
    for (int s = 0; s < ARR_NSECT; s++) {
        int st = sg->style[s], k = s, lost = -1;
        uint16_t d;
        if (st >= ARR_USER_PATTERNS || (done >> s & 1u) || !slot_unsaved(s))
            continue;
        for (int j = 0; j < ARR_NSECT; j++)     /* the newest change of the slots sharing it */
            if (sg->style[j] == st) {
                done |= 1u << j;
                if (j != k && slot_unsaved(j) && (int32_t)(app.take_t[j] - app.take_t[k]) >= 0)
                    k = j;
            }
        if (app.edit_pend >> k & 1u) {           /* its edits could not be stored yet: later */
            rc = -1;
            continue;
        }
        d = arr_pattern_copy(k, &scratch);
        if (project_pattern_save(st, &scratch) != 0) {
            rc = -1;
            continue;
        }
        app.saved[k] = d;
        app.edited[k] = 0;
        for (int j = 0; j < ARR_NSECT; j++) {
            uint16_t e;
            if (j == k || sg->style[j] != st)
                continue;
            e = arr_dirty[j];
            if (slot_unsaved(j))
                lost = j;                        /* its changes give way to the newest */
            if (arr_store_pattern(j, &scratch, e)) {
                slot_cache(j, &scratch);
                app.saved[j] = e;
                app.edited[j] = 0;
                app.edit_pend &= (uint8_t)~(1u << j);
            }
        }
        if (lost >= 0) {
            char b[24];
            cat_s(cat_s(b, "kept "), SECT_NAME[k + 1]);
            say("SHARED GROOVE", b);
        }
    }
    return rc;
}

/* (the changes before it are a step of their own; the save writes headers into the lead parts and may store a shared
 * pattern into the slots playing it: the undo's shadows then follow) */
static int save_all(void)
{
    int rc;
    undo_commit();
    rc = save_all_now();
    undo_sync();
    return rc;
}

static void fx_apply(void) { gm_fx(proj.rev_type, proj.rev_level, proj.cho_type, proj.cho_level); }

void app_start(void)
{
    memset(&app, 0, sizeof app);                 /* MODE FREE, loop L1, row 1 */
    app.cstep = 2;                               /* the chord cursor steps a bar */
    for (int s = 0; s < ARR_NSECT; s++)
        app.slot_buf[s] = -1;
    qbuf[0].index = qbuf[1].index = -1;
    qb_mount();                                  /* the QY70 style bank, if one is installed */
    if (ts.on)
        qb_unmount();                            /* (a test session: none, as a fresh FM-1) */
    project_songs_load(&songs);
    project_loops_tidy(&songs);                  /* (a loops' slot the songs no longer say they are in: a power cut
                                                  * between a save's two writes; a restore or reset of older songs) */
    arr_loops(sloops.loop);                     /* the engine reads the song's loops from here (writes: arr_edit) */
    loops_load();
    arr_leads(&leads);                           /* ... and the song's lead notes */
    leads_load();
    arr_set_quant(proj.quant);
    arr_midi_out_on(proj.mout);                  /* the tracks out on their channels */
    fx_apply();
    song_load();                                 /* (the song's tempo and transpose) */
    arr_record(sel_trk(), 0);                    /* the keys play the selected track */
    undo_reset();                                /* nothing to undo at power-on */
}

/* ------------------------------------------------------------ controls --- */
static void touch(int k)
{
    ui.touched = (int8_t)k;
    ui.touch_until = plat_ms() + 1200u;
}
/* the song's tempo (HOME's KNOB 2, HOME + SELECT) and TRANSPOSE (KNOB 3): kept in the song */
static void song_touched(void)
{
    app.songs_dirty = 1;
    app.chg++;
    ui.act_t = plat_ms();
}
/* every write into the loops (sloops.loop[]) or a song's rows: the render reads them on beat and bar lines,
 * arr_edit(1) holds it off; done (0), the songs and the song's loops are unsaved (the loops take a slot only when they
 * no longer fit the songs' pool: MEMORY FULL said then) */
static void songs_write(int on)
{
    arr_edit(on);
    if (!on) {
        song_touched();
        app.lpdirty = 1;
        if (app.lpslot < 0 && loops_sum() != app.lpsum)
            loops_slot_take();
    }
}
/* the song's tempo; by hand (KNOB 2, HOME + SELECT) it is the song's own from then on (SONG_F_TEMPO): a style picked
 * after keeps it. A style picked before that brings its tempo (style_tempo_follow) */
static void set_tempo(int bpm)
{
    song_t *g = csong();
    bpm = clampi(bpm, 40, 240);
    if (bpm == g->tempo)
        return;
    g->tempo = (uint8_t)bpm;
    arr_set_tempo(bpm);
    song_touched();
}
static void set_tempo_hand(int bpm)
{
    song_t *g = csong();
    if (!(g->flags & SONG_F_TEMPO) && clampi(bpm, 40, 240) != g->tempo)
        g->flags |= SONG_F_TEMPO;
    set_tempo(bpm);
}
static void style_tempo_follow(int i)
{
    if (!(csong()->flags & SONG_F_TEMPO))
        set_tempo(style_tempo(i));
}
static void set_transpose(int x)
{
    song_t *g = csong();
    x = clampi(x, -6, 5);
    if (x == g->transpose)
        return;
    g->transpose = (int8_t)x;
    arr_set_transpose(x);
    song_touched();
}
/* recording as played: a Chord 1 / 2 or Bass track with no notes, recorded into the first time, becomes "as played"
 * (Parallel, ARR_TF_ASPLAYED: its notes stored over the root, which the engine takes nearest C; they play as played
 * over the chord they were played on, moved by the root's move over another), its range the whole keyboard and no
 * high key (never folded); once (a type set back by hand stays). Stored into the arranger now, before the first note.
 * A track with notes (a style's comping) keeps its type: they would no longer follow the chords. 1: switched, 2: kept
 * (it has notes), 0: nothing to do */
static int rec_as_played(int s, int trk)
{
    arr_trk_t *t = &app.trk[s][trk & 7];
    if ((t->flags & ARR_TF_ASPLAYED) || (t->x.type != XT_CHORD1 && t->x.type != XT_CHORD2 && t->x.type != XT_BASS))
        return 0;
    arr_pattern_copy(s, &scratch);
    if (scratch.trk[trk & 7].count)
        return 2;
    t->x.type = XT_PARALLEL;
    t->x.lo = 0;
    t->x.hi = 127;
    t->x.hikey = XT_NOKEY;
    t->flags |= ARR_TF_ASPLAYED;
    edited(s);
    edits_flush();
    return 1;
}
/* a track kept on its chord type (rec_as_played 2): said once a power-on per track, the footer saying how meanwhile
 * (ui.follow_hint, until REC goes off or another track). 1: say it now */
static int follows_told(int trk)
{
    if (ui.follow_told >> (trk & 7) & 1u)
        return 0;
    ui.follow_told |= (uint8_t)(1u << (trk & 7));
    ui.follow_hint = 1;
    return 1;
}
/* ALGORITHM (and the Mixer's black keys): the track, D1 .. C4, then the song's lead tracks LD1, LD2 (round). REC on goes
 * on into the track picked; a lead records only in a song (in FREE / LOOP: REC off, said) */
static void set_track(int t)
{
    int r, rec = arr_recording || ui.rec_want;
    t = (t % ARR_ALLTRK + ARR_ALLTRK) % ARR_ALLTRK;
    ui.follow_hint = 0;
    if (t >= ARR_TRACKS) {                       /* a lead: proj.trk stays the pattern's track */
        app.lead = (uint8_t)(t - ARR_TRACKS + 1);
        if (ui.page == P_TRACK2)
            ui.page = P_TRACK;                   /* (a melody's Sound is one page) */
        if (rec && app.mode != ARR_SONG) {
            arr_record(t, 0);
            ui.rec_want = ui.rec_seen = 0;
            say_no("MELODIES RECORD", "IN A SONG");
            return;
        }
        arr_trk_t lb;
        arr_record(t, rec);                      /* (recording: it goes on, no count-in again) */
        say(TRACK_NAME[t], trk_sound(sel_arr(&lb)));
        return;
    }
    if (app.lead && rec)
        slot_own(eslot());                       /* from a lead to a pattern's track, recording: a user pattern first */
    app.lead = 0;
    proj.trk = (uint8_t)t;
    if (arr_recording && (r = rec_as_played(eslot(), proj.trk)) != 0) {
        char m[24];
        arr_record(proj.trk, ARR_REC_BAR);       /* recording goes on, into this track */
        if (r == 1)
            say(cat_s(cat_s(m, TRACK_NAME[proj.trk]), ": AS PLAYED"), trk_sound(&app.trk[eslot()][proj.trk]));
        else if (follows_told(proj.trk))
            say(cat_s(cat_s(m, TRACK_NAME[proj.trk]), " FOLLOWS CHORDS"), 0);
        mark_dirty();
        return;
    }
    arr_record(proj.trk, arr_recording ? ARR_REC_BAR : 0);   /* recording goes on, into this track */
    say(TRACK_NAME[proj.trk], trk_sound(&app.trk[eslot()][proj.trk]));
    mark_dirty();
}

static void song_pick(int d);
static void bars_to_loop(void);
static void copy_to(int n);
static void list_open(void);
static void list_sel(void);
static void ask_end(int yes);
static void bt_back(void);
/* ---- writing chords (the spec's REC on HOME and LOOP) into the loop playing (stopped: app.loop, the LOOP screen's).
 * Stopped: at the cursor (app.cbeat), which moves on a STEP when the chord's keys are all up; playing: on the
 * nearest beat of the loop as it plays (arr_loop_beat, the next one past half a beat, round the end), overdubbed.
 * While the chord's keys stay held, a chord growing (A C E, then G) rewrites the same beat; a key lifted and a
 * new chord: the next beat (playing: the next beat if it is the same one; stopped: the next step). A chord is stored
 * minus the transposition it plays at (xpose_now: TRANSPOSE, + the row's KEY in SONG), so it plays back as heard:
 * the keys' chords sound transposed (the engine moves them, as it moves the stored ones), so one from the keys is
 * stored as played.
 * Writing past the end makes the loop longer, a bar at a time (loop_write); past 64 beats: LOOP FULL.
 * REC on HOME in FREE is a new loop's take (free_take_*): its chords land on the nearest beat from its start. */
static char *loop_name_l(int i, char *t);
static void take_end(void);
static void keep_forget(void);
/* the step writing moves the cursor on by (the Progression list's STEP): a beat, half a bar (at least a beat), a bar
 * of app.loop */
static int step_beats(void)
{
    const loop_t *l = &sloops.loop[app.loop % ARR_LOOPS];
    int bpb = l->beats ? l->beats : 4;
    return app.cstep == 0 ? 1 : app.cstep == 1 ? (bpb / 2 > 1 ? bpb / 2 : 1) : bpb;
}
/* the cursor d (1 / -1) steps on by s beats, on the grid of s in each bar (s a bar: its beat 1; half: beats 1 and 3
 * of 4; 1: every beat): off the grid (STEP changed, or OCT moved it a beat), back goes to the grid point before it
 * and on to the one after it (4.4 with bar: back 4.1; 3.2 with half: on 3.3). OCT- / OCT+ move it a beat (s 1), the
 * keys' step writing by STEP. REC on: it may stand at the loop's end (a chord there makes the loop longer), and a
 * step on from the end skips: the loop grows to hold it, by bars of "no change" (LOOP FULL at the limit). REC off:
 * round the loop. Back past beat 0: the last bar's last grid point */
static void cursor_move(int d, int s)
{
    loop_t *l = &sloops.loop[app.loop % ARR_LOOPS];
    int len = loop_len(l), bpb = l->beats ? l->beats : 4;
    int bar = app.cbeat / bpb, p = app.cbeat % bpb, b;
    char t[8];
    if (d > 0) {
        p = (p / s + 1) * s;
        if (p >= bpb)
            bar++, p = 0;
    } else if (p % s)
        p = p / s * s;
    else if ((p -= s) < 0)
        bar--, p = (bpb - 1) / s * s;
    b = bar * bpb + p;
    if (d < 0) {
        if (b < 0)
            b = len > 0 ? (len - 1) / bpb * bpb + (bpb - 1) / s * s : 0;
    } else if (!ui.rec_chords)
        b = len > 0 ? b % len : 0;
    else if (b >= loop_max_bars(bpb) * bpb) {
        loop_name_l(app.loop % ARR_LOOPS, t);
        say_no("PROGRESSION FULL", t);
        return;
    } else if (b > len && app.cbeat < len)
        b = len;                                 /* (a step past what is left: the end first) */
    else if (b > len) {                          /* from the end: a skip, the loop grows to hold it */
        keep_forget();
        songs_write(1);
        loop_set_bars(l, (b + bpb - 1) / bpb);
        songs_write(0);
    }
    app.cbeat = (uint8_t)b;
}
/* the furthest the cursor goes in app.loop: REC on, its end (a chord there makes it longer); REC off, its last beat
 * (a ROOT / TYPE / BASS turn writes there: never past the end, growing the loop) */
static int cursor_max(void)
{
    int len = loop_len(&sloops.loop[app.loop % ARR_LOOPS]);
    return ui.rec_chords ? len : len > 0 ? len - 1 : 0;
}
/* the cursor kept in app.loop (cursor_max) */
static void cursor_clamp(void)
{
    int m = cursor_max();
    if (app.cbeat > m)
        app.cbeat = (uint8_t)m;
}
/* the chords LENGTH / BEATS hid (loops.c's loop_keep_t): app.loop's, while the Progression pages show it. Leaving
 * them (another page, progression or song) forgets them: they were never in the loop, so no save or autosave ever
 * has them, and undo has what the loop lost (a LENGTH shrink's step holds its chords) */
static struct {
    int8_t loop, song;                           /* -1: none kept */
    loop_keep_t k;
} pk = {-1, -1, {0}};
static loop_keep_t *prog_keep(void)
{
    int i = app.loop % ARR_LOOPS;
    if (pk.loop != i || pk.song != proj.song) {
        loop_keep_init(&pk.k, &sloops.loop[i]);
        pk.loop = (int8_t)i;
        pk.song = (int8_t)proj.song;
    }
    return &pk.k;
}
static void keep_forget(void) { pk.loop = -1; }
/* a frame: off the Progression pages (or another progression, another song), the hidden chords are gone */
static void keep_poll(void)
{
    if (pk.loop >= 0 && ((ui.page != P_LOOP && ui.page != P_LOOP2) || pk.loop != app.loop % ARR_LOOPS ||
                         pk.song != proj.song))
        keep_forget();
}
/* the loop the keys write into: the one playing (playing), else app.loop */
static int rec_loop(void)
{
    int ln = arr_loop_now;
    return arr_playing && ln >= 0 && ln < ARR_LOOPS ? ln : app.loop % ARR_LOOPS;
}
/* chord c (as heard: transposed) on beat b of loop i: 0 written, -1 LOOP FULL (said) */
static int chord_write(int i, int b, chord_t c)
{
    int r;
    char t[8];
    if (b >= loop_len(&sloops.loop[i]))
        keep_forget();                           /* (it grows into beats clear: the hidden chords gone first) */
    songs_write(1);
    r = loop_write(&sloops.loop[i], b, chord_shift(c, -xpose_now()));
    songs_write(0);
    if (r < 0) {
        loop_name_l(i, t);
        say_no("PROGRESSION FULL", t);
    } else {
        ui.wrote_t = plat_ms();
        ui.wrote_loop = (uint8_t)i;
        ui.wrote_beat = (uint8_t)b;
        ui.rec_wrote = 1;                        /* (HOME's "chords land ..." goes) */
    }
    return r;
}
/* the chord at the cursor (app.loop's, as heard) turned d: what 0 ROOT, 1 TYPE (one below maj: "·", no change
 * there: loop_unwrite), 2 BASS ("-" one below C) */
static void chord_turn(int what, int d)
{
    int l = app.loop % ARR_LOOPS, has, b = app.cbeat;
    chord_t c = chord_shift(cursor_chord(&sloops.loop[l], b, &has), xpose_now());
    if (what == 0)
        c.root = (uint8_t)((c.root + 12 + d) % 12);
    else if (what == 1) {                        /* TYPE: "-" (no chord here), then along TYPE_ORDER; it stops at
                                                  * both ends */
        int was = has ? type_rank(c.type) : -1, r = clampi(was + d, -1, NTYPE_ORDER - 1);
        if (r == was)
            return;
        if (r < 0) {
            songs_write(1);
            loop_unwrite(&sloops.loop[l], b);
            songs_write(0);
            return;
        }
        c.type = TYPE_ORDER[r];
    } else {
        int cur = c.bass == CH_NOBASS ? -1 : (int)c.bass;
        cur += d;
        if (cur < -1)
            cur = 11;
        else if (cur > 11)
            cur = -1;
        c.bass = cur < 0 ? CH_NOBASS : (uint8_t)cur;
    }
    chord_write(l, b, c);
}
/* CLEAR CHORD (the Progression list): the cursor's beat back to "·" (no change there), a step of its own */
static void act_clear_chord(void)
{
    loop_t *l = &sloops.loop[app.loop % ARR_LOOPS];
    int b = app.cbeat;
    if (b >= loop_len(l) || b >= ARR_LOOP_BEATS || l->ch[b] == LC_SAME) {
        say_no("CLEAR CHORD", "NONE HERE");
        return;
    }
    undo_commit();                               /* (what came before: its own step) */
    undo_hint("CLEAR CHORD");
    songs_write(1);
    loop_unwrite(l, b);
    songs_write(0);
    undo_commit();                               /* one step */
    say("CHORD CLEARED", 0);
}
/* the beat nearest now of loop l playing (an empty loop: of the pattern's bar). A bar's first chord played within its
 * first beat (nothing written this REC on or after that downbeat) is the downbeat's, not the next beat's: a chord a
 * little late on the one */
static int live_beat(const loop_t *l)
{
    uint32_t lb, tk, ab, n = (uint32_t)loop_len(l), bpb = l->beats ? l->beats : 4u;
    int up;
    do {
        lb = arr_loop_beat;
        tk = arr_beat_tick;
        ab = arr_beats;
    } while (lb != arr_loop_beat || tk != arr_beat_tick || ab != arr_beats);
    up = tk % ARR_PPQ > ARR_PPQ / 2;
    if (!n)
        return (int)((tk / ARR_PPQ + (uint32_t)up) % bpb);
    if (up && lb % bpb == 0 && ui.lw_abs < (int32_t)ab)
        up = 0;                                  /* (the bar's first chord, late: its downbeat) */
    ui.lw_now = (int32_t)ab + up;                /* (the beat it lands on, counted as arr_beats) */
    return (int)((lb + (uint32_t)up) % n);
}
/* the take's beat now: from its downbeat, the nearest (below 0: before it); a bar's first chord within its first
 * beat: that downbeat (as live_beat) */
static int32_t take_beat(void)
{
    uint32_t b, tk;
    int32_t fb, bpb = sloops.loop[ui.take_loop % ARR_LOOPS].beats ? sloops.loop[ui.take_loop % ARR_LOOPS].beats : 4;
    do {
        b = arr_beats;
        tk = arr_beat_tick;
    } while (b != arr_beats || tk != arr_beat_tick);
    fb = (int32_t)(b - ui.take_b0);
    if (tk % ARR_PPQ > ARR_PPQ / 2 && !(fb >= 0 && fb % bpb == 0 && ui.take_last < fb))
        fb++;
    return fb;
}
static void take_poll(void);
/* a chord recognised on the keys (chord_keys): written when REC writes chords, or into the take */
/* the chord held keys make: fingered, or with Setup's ONE-FINGER CHORDS */
static int keys_chord(const uint8_t *n, int cnt, chord_t *c)
{
    return proj.easy & 1u ? chord_one_finger(n, cnt, c) : chord_recognize(n, cnt, c);
}
static void chord_played(const uint8_t *n, int cnt)
{
    chord_t ch;
    int prev = ui.centry, l, b;
    if ((!ui.take && !ui.rec_chords) || !keys_chord(n, cnt, &ch))
        return;
    ch = chord_shift(ch, xpose_now());           /* as heard (the engine moves the keys' chords too) */
    l = ui.take ? ui.take_loop : rec_loop();
    if (prev >= 0 && !ui.clifted) {              /* the chord still being built: its beat again */
        chord_write(l, prev, ch);
        return;
    }
    ui.clifted = 0;
    if (ui.take) {                               /* the take: from its downbeat (waiting: it sounds, not written) */
        int32_t tb;
        take_poll();                             /* (the band started since the frame's poll: the take with it) */
        tb = ui.take == 2 && arr_playing ? take_beat() : ui.take == 1 && count_lands() ? 0 : -1;
        if (tb < 0)
            return;
        if (tb == prev)
            tb++;
        if (chord_write(l, (int)tb, ch) < 0) {
            take_end();                          /* (full: the take ends there) */
            return;
        }
        ui.centry = (int8_t)tb;
        ui.centry_step = 0;
        ui.take_any = 1;
        if (tb > ui.take_last)
            ui.take_last = (int16_t)tb;
        return;
    }
    if (arr_playing) {                           /* in time: the nearest beat */
        int len = loop_len(&sloops.loop[l]);
        if (arr_sect == SEC_INTRO) {
            say("WRITE", "after the Intro");     /* (the loop has not started) */
            return;
        }
        if (ui.mode_wait || arr_loop_now != l) { /* the loop asked for has not started: its place is not known */
            say("WRITE", "from the next bar");
            return;
        }
        if (arr_pre && !count_lands())
            return;                              /* PLAY's count-in: it sounds, not written */
        if (arr_pre) {
            b = 0;                               /* ... its last half beat: on the loop's first beat */
            ui.lw_now = 0;
        } else
            b = live_beat(&sloops.loop[l]);
        if (b == prev && len > 0) {
            b = (b + 1) % len;                   /* a change on the same beat: the next one */
            ui.lw_now++;
        }
        ui.centry = (int8_t)(chord_write(l, b, ch) == 0 ? b : -1);
        ui.centry_step = 0;
        if (ui.centry >= 0 && ui.lw_now > ui.lw_abs)
            ui.lw_abs = ui.lw_now;
        return;
    }
    if (prev >= 0 && ui.centry_step)             /* a key lifted, a new chord with keys still held: the next step */
        cursor_move(1, step_beats());
    ui.centry = (int8_t)(chord_write(l, app.cbeat, ch) == 0 ? app.cbeat : -1);
    ui.centry_step = 1;
}
/* the keys held as chords (KM_CHORD), to the chord recogniser (every change); a chord heard: written (REC); the keys
 * all up after a chord written at the cursor: it moves on a step */
static void easy_sound(const uint8_t *n, int cnt);
static void chord_heard(const uint8_t *n, int c)
{
    if (arr_keys_held(n, c, proj.easy & 1u)) {
        app.played = 1;
        sp_chord_keys(n, c);                     /* (the screen reader: the chord's name) */
        easy_sound(n, c);
        chord_played(n, c);
    }
}
/* One-finger chords: one or two keys may be the start of more, so they count as a chord EASY_MS after the last of
 * them went down, or when one is lifted first (a short tap) */
#define EASY_MS 40u
static void easy_poll(int now)
{
    uint8_t c = ui.ez_n;
    if (c && (now || plat_ms() - ui.ez_t >= EASY_MS)) {
        ui.ez_n = 0;
        chord_heard(ui.ez_note, c);
    }
}
static void chord_keys(void)
{
    uint8_t n[NKEYS];
    int c = 0;
    for (int i = 0; i < NKEYS; i++)
        if (ui.kmode[i] == KM_CHORD)
            n[c++] = ui.knote[i];
    if (c < ui.cheld)
        easy_poll(1);
    if (c < ui.cheld && ui.centry >= 0)
        ui.clifted = 1;                          /* a key up: the chord written is done */
    if (proj.easy & 1u && c > ui.cheld && c < 3) {
        ui.cheld = (uint8_t)c;
        ui.ez_n = (uint8_t)c;
        ui.ez_note[0] = n[0];
        ui.ez_note[1] = n[c - 1];
        ui.ez_t = plat_ms();
        return;
    }
    ui.ez_n = 0;
    ui.cheld = (uint8_t)c;
    chord_heard(n, c);
    if (!c)
        easy_sound(0, 0);
    if (!c && ui.centry >= 0) {
        if (ui.centry_step)
            cursor_move(1, step_beats());
        ui.centry = -1;
        ui.clifted = 0;
    }
}
/* REC writing chords on / off (HOME and LOOP in LOOP mode) */
static void loop_rec_toggle(void)
{
    char t[16];
    ui.rec_chords = (uint8_t)!ui.rec_chords;
    ui.centry = -1;
    ui.clifted = 0;
    ui.lw_abs = -1;                              /* (nothing written yet this REC: live_beat) */
    ui.rec_wrote = 0;
    if (!ui.rec_chords) {                        /* off at the loop's end: the start of the last bar written (a knob
                                                  * there changes that bar's chord, OCT- walks back by bars) */
        const loop_t *l = &sloops.loop[app.loop % ARR_LOOPS];
        int len = loop_len(l), bpb = l->beats ? l->beats : 4;
        if (len > 0 && app.cbeat >= len)
            app.cbeat = (uint8_t)((len - 1) / bpb * bpb);
    }
    cursor_clamp();                              /* (an empty loop: beat 0) */
    if (!ui.rec_chords) {
        say("WRITE OFF", 0);
        return;
    }
    loop_name_l(rec_loop(), cat_s(t, "INTO "));
    say("WRITE CHORDS", t);
}
/* ---- REC on HOME in FREE: a new loop. Into the first empty loop (its beats a bar the pattern's); from the next
 * downbeat (playing) or from PLAY; REC again ends it, rounded up to whole bars (free_rec_bars), and it plays (MODE
 * LOOP): "NEW LOOP L9". The transport stopping, or the keys leaving chords (another screen), ends it too. Nothing
 * written: no loop */
static void free_take_toggle(void)
{
    char b[24];
    int i, bpb = clampi(app.hdr[eslot()].beats, 2, 7);
    if (ui.take) {
        take_end();
        return;
    }
    for (i = 0; i < ARR_LOOPS && sloops.loop[i].bars; i++)
        ;
    if (i == ARR_LOOPS) {
        say_no("NO EMPTY PROG", "CLEAR ONE (SEL)");
        return;
    }
    ui.take_loop = (uint8_t)i;
    ui.take_any = 0;
    ui.rec_wrote = 0;
    ui.take_last = -1;
    ui.centry = -1;
    if (sloops.loop[i].beats != bpb) {
        songs_write(1);
        loop_set_beats(&sloops.loop[i], bpb);
        songs_write(0);
    }
    if (arr_playing) {                           /* from the next downbeat of the pattern playing */
        uint32_t nb, tk;
        do {
            nb = arr_beats;
            tk = arr_beat_tick;
        } while (nb != arr_beats || tk != arr_beat_tick);
        ui.take_b0 = nb - tk / ARR_PPQ + (uint32_t)bpb;
        ui.take = 2;
    } else
        ui.take = 1;                             /* from PLAY (take_poll) */
    loop_name_l(i, cat_s(b, "NEW PROGRESSION "));   /* (when it starts: HOME's line says, "starts at the next bar") */
    say("RECORDING", b);
}
/* the take ends: its loop rounded to whole bars and said; 1 = kept (a chord written), 0 = no loop */
static int take_finish(void)
{
    loop_t *l = &sloops.loop[ui.take_loop % ARR_LOOPS];
    int bpb = l->beats ? l->beats : 4, n = ui.take == 2 && arr_playing ? take_beat() : ui.take_pos;
    char t[8];
    ui.take = 0;
    ui.centry = -1;
    if (!ui.take_any) {
        say_no("NO CHORDS", "no new progression");
        return 0;
    }
    if (n < ui.take_last + 1)
        n = ui.take_last + 1;
    songs_write(1);
    loop_set_bars(l, free_rec_bars(n, bpb));
    songs_write(0);
    loop_name_l(ui.take_loop, t);
    say("NEW PROGRESSION", t);
    return 1;
}
/* ... and it plays (MODE LOOP) */
static void take_end(void)
{
    if (take_finish()) {
        app_loop_set(ui.take_loop);
        mode_set(ARR_LOOP);
    }
}
/* writing chords stops: the take ends (kept, MODE left as it is), REC's writing off */
static void chord_rec_stop(void)
{
    if (ui.take)
        take_finish();
    ui.rec_chords = 0;
    ui.centry = -1;
}
/* each frame: the take waiting starts with PLAY; on, it follows the transport (stopped: it ends) and ends full */
static void take_poll(void)
{
    if (ui.take == 1 && arr_playing && !arr_pre) {
        ui.take = 2;                             /* PLAY (after its count-in): beat 0 is the take's first */
        ui.take_b0 = 0;
        ui.take_pos = 0;
    } else if (ui.take == 2) {
        const loop_t *l = &sloops.loop[ui.take_loop % ARR_LOOPS];
        int bpb = l->beats ? l->beats : 4;
        if (!arr_playing)
            take_end();
        else if ((ui.take_pos = take_beat()) >= loop_max_bars(bpb) * bpb)
            take_end();                          /* 64 beats: as long as a loop gets */
    }
}
/* loop i (HOME + white key, PRESETS on HOME / LOOP): MODE LOOP on it (while playing, from the next bar line); the
 * loop playing picked again: FREE */
static void loop_pick(int i)
{
    char t[16];
    if (i < 0 || i >= ARR_LOOPS)
        return;
    if (arr_mode == ARR_LOOP && (arr_playing ? arr_loop_now == i : app.loop == i)) {   /* stopped: the one picked */
        mode_set(ARR_FREE);
        say("FOLLOW", "no progression");
        return;
    }
    app_loop_set(i);
    mode_set(ARR_LOOP);
    loop_label(i, t);
    say(arr_playing ? "NEXT" : "PROGRESSION", t);
}
/* HOME held + a key: a loop (white 1..16) or a section (black 1..5: Intro, Main A, Main B, Fill, Ending); the
 * other black keys do nothing */
static const uint8_t HOME_SECT[5] = {SEC_INTRO, SEC_A, SEC_B, SEC_FILL, SEC_END};
static int song_rec_loop(int w);
static void song_rec_sect(int sec);
static void home_key(int k)
{
    int w = ordinal(WHITE_K, 16, k), b = ordinal(BLACK_K, 11, k);
    if (w >= 0 && ui.song_rec && app.mode == ARR_SONG)
        song_rec_loop(w);                        /* REC on SONG: the loop into the song's row, the song plays on */
    else if (w >= 0)
        loop_pick(w);
    else if (b >= 0 && b < 5) {
        int sec = HOME_SECT[b];
        if (sec == SEC_FILL && arr_playing && (arr_sect == SEC_INTRO || arr_sect == SEC_END)) {
            say("NO FILL", arr_sect == SEC_INTRO ? "in the Intro" : "in the Ending");   /* (the engine's rule) */
            return;
        }
        arr_section(sec);
        if (ui.song_rec && app.mode == ARR_SONG && (sec == SEC_A || sec == SEC_B))
            song_rec_sect(sec);                  /* REC on SONG: the row's section too */
        if (sec == SEC_FILL && arr_playing)      /* the Fill it will be, by the Main playing */
            sec = arr_sect == SEC_B || arr_sect == SEC_FILL_BA ? SEC_FILL_BA : SEC_FILL_AB;
        say(arr_playing ? "NEXT" : "FIRST", SECT_NAME[sec]);
        ui.msg_first = !arr_playing;             /* "FIRST ..." goes when PLAY starts it */
    }                                            /* black keys 6..11: nothing */
}
/* what the keys do: the screen says (the spec's Keys table) */
enum { KR_NONE, KR_CHORDS, KR_TRACK, KR_PICK };
static int key_role(void)
{
    if (ui.page == P_HOME || ui.page == P_LOOP || ui.page == P_LOOP2)
        return KR_CHORDS;
    if (ui.page == P_PATTERN || ui.page == P_PATSET || ui.page == P_TRACK || ui.page == P_TRACK2 || ui.page == P_NOTES)
        return KR_TRACK;
    if (ui.page == P_MIXER || ui.page == P_TONE)
        return KR_PICK;
    return song_page() ? KR_PICK : KR_NONE;
}
/* stopped, a chord played on the keys sounds while they are held (step writing is not blind): each key on C1's
 * channel with C1's sound (the section's), ending at its release. Playing, the band plays the chord */
#define SOUND_TRK 4                              /* C1 */
static void chord_sound(int k, int on)
{
    const arr_trk_t *t = &app.trk[eslot()][SOUND_TRK];
    uint32_t ch = t->chan & 15u;
    if (on) {
        if (arr_playing || ch == 9u || (ui.ksound >> k & 1u) || proj.easy & 1u)   /* (easy_sound) */
            return;
        if (!ui.ksound) {                        /* (the first key: C1's sound, as the band would play it) */
            gm_midi(0xC0u | ch, t->program & 127u, 0);
            gm_midi(0xB0u | ch, 7, t->vol & 127u);
        }
        ui.ksound |= 1u << k;
        ui.ksound_ch[k] = (uint8_t)ch;
        ui.ksound_note[k] = (uint8_t)clampi(ui.knote[k] + xpose_now(), 0, 127);   /* transposed, as everything */
        gm_midi(0x90u | ch, ui.ksound_note[k], 90);
    } else if (ui.ksound >> k & 1u) {
        ui.ksound &= ~(1u << k);
        gm_midi(0x80u | ui.ksound_ch[k], ui.ksound_note[k], 0);
    }
}
/* One-finger chords, stopped: the chord's notes sound, not the keys' (one key is a whole chord), from its root up on
 * C1's channel, until the next chord or until every key is up (cnt 0) */
static void easy_sound(const uint8_t *n, int cnt)
{
    const arr_trk_t *t = &app.trk[eslot()][SOUND_TRK];
    chord_t c;
    uint32_t m;
    while (ui.ez_nsnd)
        gm_midi(0x80u | ui.ez_ch, ui.ez_snd[--ui.ez_nsnd], 0);
    if (!cnt || arr_playing || !(proj.easy & 1u) || (t->chan & 15u) == 9u || !keys_chord(n, cnt, &c))
        return;
    ui.ez_ch = t->chan & 15u;
    gm_midi(0xC0u | ui.ez_ch, t->program & 127u, 0);
    gm_midi(0xB0u | ui.ez_ch, 7, t->vol & 127u);
    m = chord_tones(c.type);
    for (int i = 0; i < 12 && ui.ez_nsnd < 4; i++)
        if (m >> i & 1u) {
            ui.ez_snd[ui.ez_nsnd] = (uint8_t)(54 + (c.root + 6) % 12 + i + xpose_now());   /* F#3.. as the keys' middle */
            gm_midi(0x90u | ui.ez_ch, ui.ez_snd[ui.ez_nsnd++], 90);
        }
}
/* Sound's preview: KNOB 1 (Sound) or PRESETS (the family) turned plays a short note in the new sound, on the
 * instrument's channel straight into the synth (as chord_sound: not out over MIDI), when it would not be heard
 * otherwise: stopped, or playing while the instrument plays nothing (no notes in the section playing, a melody with
 * none, muted). Never while recording or armed (the keys' notes are the take's), never the drums (their kit has no
 * Sound knob). The middle of the instrument's range (as far as 36..84 goes: a bass low, a melody's middle C) at a
 * moderate velocity, PREVIEW_MS long; a fast turn plays one every PREVIEW_GAP_MS, the sound reached by then (the
 * last wins) */
#define PREVIEW_MS 300u
#define PREVIEW_GAP_MS 120u
#define PREVIEW_VEL 90u
static void sound_preview(void) { ui.pv_want = 1; }
static void preview_end(void)
{
    if (!ui.pv_on)
        return;
    gm_midi(0x80u | ui.pv_ch, ui.pv_note, 0);
    ui.pv_on = 0;
}
static void preview_poll(void)
{
    uint32_t now = plat_ms(), ch, prog, vol;
    int lo, hi, quiet;
    if (ui.pv_on && (now - ui.pv_t >= PREVIEW_MS || arr_recording || ui.rec_want))
        preview_end();
    if (!ui.pv_want || (ui.pv_t && now - ui.pv_t < PREVIEW_GAP_MS))
        return;                                  /* (the last one too near: this one waits, the sound reached then plays) */
    ui.pv_want = 0;
    if (ui.page != P_TRACK || arr_recording || ui.rec_want || ui.take || ui.rec_chords || ui.song_rec)
        return;
    if (app.lead) {
        const lead_trk_t *l = sel_lead();
        ch = l->chan & 15u;
        prog = l->program & 127u;
        vol = l->vol & 127u;
        lo = 0;
        hi = 127;
        quiet = !leads_count(&leads, -1, (app.lead - 1) & 1) || app.mode != ARR_SONG;
    } else {
        const arr_trk_t *t = &app.trk[eslot()][proj.trk & 7];
        ch = t->chan & 15u;
        prog = t->program & 127u;
        vol = t->vol & 127u;
        lo = t->x.lo;
        hi = t->x.hi;
        quiet = !t->count;
    }
    if (ch == 9u || (arr_playing && !quiet && !trk_muted(sel_trk())))
        return;                                  /* (the drums; the band plays it now: heard already) */
    preview_end();
    lo = clampi(lo, 36, 84);
    hi = clampi(hi, lo, 84);
    ui.pv_ch = (uint8_t)ch;
    ui.pv_note = (uint8_t)((lo + hi) / 2);
    gm_midi(0xC0u | ch, prog, 0);                /* (the sound the band gives it anyway, at its next note) */
    gm_midi(0xB0u | ch, 7, vol);
    gm_midi(0x90u | ch, ui.pv_note, PREVIEW_VEL);
    ui.pv_on = 1;
    ui.pv_t = now ? now : 1u;
}
static void song_key(int k);
static void key_down(int k)
{
    int r = key_role(), b = ordinal(BLACK_K, 11, k);
    ui.knote[k] = (uint8_t)key_note(k);
    ui.kmode[k] = KM_NONE;
    if (ui.ask && (ui.btn >> B_HOME & 1u || ui.btn >> B_SAVE & 1u)) {
        ui.btn_used |= ui.btn;                   /* a question: no shortcut, no copy (SEL yes, HOME no) */
        return;
    }
    if (ui.btn >> B_HOME & 1u) {                 /* HOME held: a shortcut (its release is no page press) */
        ui.btn_used |= 1u << B_HOME;
        home_key(k);
    } else if (ui.btn >> B_SAVE & 1u) {          /* SAVE held + a white key: copy here (no save on its release); on */
        ui.btn_used |= 1u << B_SAVE;             /* SONG nothing: a white key there adds a row by itself */
        if (ordinal(WHITE_K, 16, k) >= 0 && !song_page())
            copy_to(ordinal(WHITE_K, 16, k));
    } else if (r == KR_CHORDS) {
        ui.kmode[k] = KM_CHORD;
        chord_sound(k, 1);
        chord_keys();
    } else if (r == KR_TRACK) {
        ui.kmode[k] = KM_PLAY;
        arr_key(ui.knote[k], 1, app.lead ? clampi(sel_lead()->vel, 1, 127) : 100);   /* the selected track's sound;
                                                 * recorded when recording (a lead: its VELOCITY) */
        if (ui.page == P_NOTES && !arr_recording && !ui.rec_want)
            ne_key(ui.knote[k]);                 /* Notes: at an empty place, entered */
    } else if (r == KR_PICK && song_page())
        song_key(k);                             /* SONG: white the row's loop, black its mutes */
    else if (r == KR_PICK && b >= 0 && b < ARR_ALLTRK)
        set_track(b);                            /* the mixer: black key i, track i (9, 10: LD1, LD2) */
}
static void key_up(int k)
{
    uint8_t m = ui.kmode[k];
    ui.kmode[k] = KM_NONE;
    if (m == KM_PLAY) {
        arr_key(ui.knote[k], 0, 0);
        ne_key_up();
    }
    else if (m == KM_CHORD)
        chord_keys();
    chord_sound(k, 0);
}
/* REC where the keys play chords (HOME, LOOP): a take running ends; in FREE on HOME a new loop's take starts; else
 * chords are written into the loop. In SONG, first MODE LOOP on the row's loop ("SONG PAUSED"; PLAY on SONG goes back);
 * on LOOP in FREE, MODE LOOP on the loop it shows (you edit what you hear) */
static void rec_chords_button(void)
{
    char t[16];
    if (ui.take || (!ui.rec_chords && app.mode == ARR_FREE && ui.page == P_HOME)) {
        free_take_toggle();
        return;
    }
    if (!ui.rec_chords && app.mode == ARR_SONG) {
        const song_t *g = csong();
        int ln = arr_loop_now;
        app_loop_set(ln >= 0 && ln < ARR_LOOPS ? ln
                     : g->nrows ? g->row[app.row < g->nrows ? app.row : 0].loop % ARR_LOOPS : app.loop);
        mode_set(ARR_LOOP);
        loop_rec_toggle();
        loop_name_l(app.loop, cat_s(t, "EDITING "));
        say("SONG PAUSED", t);
        return;
    }
    if (!ui.rec_chords && app.mode == ARR_FREE)
        mode_set(ARR_LOOP);
    loop_rec_toggle();
}
/* REC records what the keys play on this screen (principle 2): when they stop doing that (another screen), it ends.
 * Track REC ends leaving SEQ / EDIT; writing chords (and a new loop's take, which keeps what it has) ends leaving
 * HOME / LOOP. (One rule, so REC never records into what the keys no longer play) */
static void rec_follow_keys(void)
{
    int r = key_role();
    if (r == ui.role_was)
        return;
    ui.role_was = (uint8_t)r;
    if (r != KR_TRACK && (ui.rec_want || arr_recording)) {
        arr_record(sel_trk(), 0);
        ui.rec_want = ui.rec_seen = 0;
        say("RECORD OFF", 0);
    }
    if (r != KR_CHORDS) {
        if (ui.take)
            take_end();
        else if (ui.rec_chords) {
            ui.rec_chords = 0;
            ui.centry = -1;
            say("WRITE OFF", 0);
        }
    }
}

/* ---- SONG (HOME's next pages): the song's rows. White key n: the row at the cursor plays Ln (row_tap: on the END row
 * a row is added; never a REPEAT, that is the REPEAT knob's), the cursor to the row after; black keys 1-10: the row's
 * mutes (D1 D2 PC BA C1 C2 C3 C4, LD1 LD2; the row playing: heard at once; on the END row: the last row's, the one just
 * added). Every write to the rows goes through songs_write (the render reads them at each block's start). Rows are
 * only set or added here, never moved (INSERT / DELETE ROW: stopped only), so the row playing keeps its index (the
 * sections PROG marks to go are deleted while playing too: the engine renumbers the row playing, marks_poll) */
/* the Song page's rows after r slide into place: a section inserted at r (+1) or deleted there (-1) */
static void song_anim(int r, int d)
{
    ui.sg_anim_r = (int8_t)r;
    ui.sg_anim_d = (int8_t)d;
    ui.sg_anim_t = plat_ms();
}
static void marks_insert(int r);
static uint32_t marks_now(void);
/* a white key on Song: a section playing progression w inserted at the cursor (on END: added); the section that was
 * there and those after it move down (sliding), the cursor with it, so keys typed one after another go in in order.
 * Playing: not at or before the section playing (the engine follows the rows by number: STOP FIRST) */
static void song_tap(int w)
{
    song_t *g = csong();
    int r = app.row, before = leads.n;
    if (r < g->nrows && arr_playing && arr_mode == ARR_SONG && arr_row < g->nrows && r <= arr_row) {
        say_no("INSERT SECTION", "STOP FIRST");
        return;
    }
    if (g->nrows >= ARR_ROWS || r > g->nrows) {
        say_no("SONG FULL", "32 SECTIONS");
        return;
    }
    songs_write(1);                              /* (the rows, their lead notes and marks together) */
    if (r < g->nrows) {
        row_insert(g, r);
        leads_row_insert(&leads, r);
        marks_insert(r);
        row_tap(g, r, w);                        /* (the new section in the place made: its defaults) */
        arr_rows_skip(ui.marks_sent = marks_now());
        leads.gen++;
    } else
        r = row_tap(g, r, w);
    songs_write(0);
    if (before && r < g->nrows - 1)
        lead_changed(0, before);
    song_anim(r, 1);                             /* (the rows after it slide down) */
    sp_section_added(r);                         /* (the screen reader: the new section, as the screen shows it) */
    ui.row_follow = 0;                           /* (writing: the cursor stays where the keys write) */
    app.row = (uint8_t)(r + 1 <= g->nrows ? r + 1 : g->nrows);
}
/* the row the mutes and sections REC writes go to: playing (rows started), the one playing; else the cursor's */
static int song_rec_row(void)
{
    return ui.song_rec && arr_playing && arr_mode == ARR_SONG && arr_loop_now >= 0 ? arr_row : app.row;
}
static void song_key(int k)
{
    song_t *g = csong();
    int w = ordinal(WHITE_K, 16, k), b = ordinal(BLACK_K, 11, k), r = song_rec_row(), on;
    if (w >= 0) {
        song_tap(w);
        return;
    }
    if (b < 0 || b >= ARR_ALLTRK)
        return;                                  /* black key 11: nothing */
    if (!g->nrows) {
        say_no("NO SECTIONS", "WHITE KEYS FIRST");
        return;
    }
    if (r >= g->nrows)
        return;                                  /* the END row: no section, nothing to mute */
    songs_write(1);
    if (b >= ARR_TRACKS)                         /* 9, 10: the lead tracks' */
        g->row[r].lmute ^= (uint8_t)(1u << (b - ARR_TRACKS));
    else
        g->row[r].mute ^= (uint8_t)(1u << b);
    songs_write(0);
    on = b >= ARR_TRACKS ? g->row[r].lmute >> (b - ARR_TRACKS) & 1u : g->row[r].mute >> b & 1u;
    if (arr_playing && arr_mode == ARR_SONG && arr_loop_now >= 0 && r == arr_row)
        arr_track_mute(b, on);                   /* the row playing: heard now (its next start would anyway) */
    say(TRACK_NAME[b], on ? "muted" : "plays");
}
/* REC on SONG (with PLAY): the player's changes into the rows. HOME + white key w: the loop goes into the row playing,
 * or, its last bar playing, into the row after it (after the last row: a row added); the song plays on (the engine
 * reads the rows at each block: the row playing's loop is heard from its next beat, the next row's at its start). No rows playing yet (an empty song), or the song's Ending playing: a row
 * at the end (from an empty song it starts at the next bar line). Stopped: as a tap at the cursor */
static int song_rec_loop(int w)
{
    song_t *g = csong();
    int n = g->nrows, r = arr_row, at = n, res;
    char a[12], t[16];
    if (!arr_playing) {
        song_tap(w);
        return 0;
    }
    if (n && arr_loop_now >= 0 && r < n && arr_sect != SEC_END) {   /* (the Ending: the rows are done, a row added) */
        const row_t *cw = &g->row[r];
        const loop_t *l = &sloops.loop[cw->loop % ARR_LOOPS];
        int per = loop_len(l) > 0 ? loop_len(l) : 4, len = per * (cw->rep ? cw->rep : 1);
        int bpb = clampi(app.hdr[eslot()].beats, 1, 7), el, left;
        uint32_t lb, tk, rp;
        do {
            lb = arr_loop_beat;
            tk = arr_beat_tick;
            rp = arr_rep;
        } while (lb != arr_loop_beat || tk != arr_beat_tick || rp != arr_rep);
        el = (int)rp * per + (int)lb;            /* beats into the row */
        left = bpb - (int)(tk / ARR_PPQ) % bpb;  /* beats to the bar line (rows end on the pattern's bar lines) */
        at = arr_sect != SEC_INTRO && el + left >= len ? r + 1 : r;
    }
    songs_write(1);
    if (at < n) {
        g->row[at].loop = (uint8_t)w;
        res = at;
    } else
        res = row_tap(g, n, w);
    songs_write(0);
    if (res < 0) {
        say_no("SONG FULL", "32 SECTIONS");
        return -1;
    }
    ui.row_marks &= ~(1u << res);                /* (a section marked to go, given a progression: kept) */
    itoa_u((uint32_t)res + 1u, cat_s(a, "SECTION "));
    loop_label(w, t);
    say(a, t);
    return res;
}
/* REC on SONG, HOME + black 2 / 3 (Main A / B): the row's section too (its "+ fill" kept) */
static void song_rec_sect(int sec)
{
    song_t *g = csong();
    int r = song_rec_row();
    if (r >= g->nrows)
        return;
    songs_write(1);
    g->row[r].sect = (uint8_t)(row_nofill(&g->row[r]) ? (sec == SEC_B ? ROW_B_NOFILL : ROW_A_NOFILL)
                                                     : (sec == SEC_B ? ROW_B : ROW_A) + row_fill(&g->row[r]));
    songs_write(0);
}
/* REC on SONG: on (MODE SONG first; playing, from the cursor's row at the next bar line; stopped, PLAY on SONG
 * starts row 1, SEL's PLAY FROM ROW the cursor's) / off */
static void song_rec_toggle(void)
{
    const song_t *g = csong();
    if (ui.song_rec) {
        ui.song_rec = 0;
        say("REC OFF", 0);
        return;
    }
    if (app.mode != ARR_SONG) {
        mode_set(ARR_SONG);
        if (arr_playing)                         /* (from the next bar line) */
            arr_mode_song(g, app.row < g->nrows ? app.row : 0);
    }
    ui.song_rec = 1;
    say("REC SECTIONS", arr_playing ? "HOME + keys" : "PLAY, HOME + keys");
}
/* SONG's knobs: SECTION (the cursor; the END row after the last), PROG, GROOVE, REPEAT; page 2: TRANSPOSE (the cursor
 * section's own; PRESETS steps the sections), the song's INTRO, ENDING, AT END (the song itself: HOME + PRESETS) */
static void song_knob(int k, int32_t e)
{
    song_t *g = csong();
    row_t *w = app.row < g->nrows ? &g->row[app.row] : 0;
    int d = e > 0 ? 1 : -1, v = 0, to = 0;
    uint8_t *f = 0;
    if (ui.page == P_SONG2 && k > 0) {           /* the song's INTRO, ENDING, AT END */
        f = k == 1 ? &g->intro : k == 2 ? &g->ending : &g->at_end;
        if (*f == (uint8_t)(d > 0))
            return;
        songs_write(1);
        *f = (uint8_t)(d > 0);
        songs_write(0);
        return;
    }
    if (k == 0 && ui.page == P_SONG) {           /* SECTION: the cursor (it stops following the song) */
        app.row = (uint8_t)clampi(app.row + accel(EN_K1, e), 0, g->nrows);
        ui.row_follow = 0;
        return;
    }
    if (!w) {                                    /* the END row: PROG up adds a section (P1), the cursor on it */
        if (ui.page == P_SONG && k == 1 && d > 0) {
            int r;
            songs_write(1);
            r = row_tap(g, g->nrows, 0);
            songs_write(0);
            if (r < 0) {
                say_no("SONG FULL", "32 SECTIONS");
                return;
            }
            ui.row_follow = 0;
            app.row = (uint8_t)r;
            song_anim(r, 1);
        }
        return;
    }
    if (ui.page == P_SONG && k == 1) {           /* PROG: "-" below P1 marks the section to go (any number of them;
                                                  * all go when the Song pages are left: marks_poll); up again keeps
                                                  * it, as it was (P1: marking changes nothing in it) */
        if (ui.row_marks >> app.row & 1u) {
            if (d > 0)
                ui.row_marks &= ~(1u << app.row);
            return;
        }
        if (d < 0 && w->loop == 0) {             /* (its row says so: "- section removed"; playing, it is passed
                                                  * over from now: arr_rows_skip) */
            ui.row_marks |= 1u << app.row;
            return;
        }
    }
    if (ui.page == P_SONG2) {                    /* TRANSPOSE: the cursor's section's (PRESETS steps the sections) */
        v = w->key;
        to = clampi(v + (int)e, -6, 5);   /* (12 steps: no acceleration) */
    } else if (k == 1) {
        v = w->loop;
        to = clampi(v + accel(EN_K2, e), 0, ARR_LOOPS - 1);
    } else if (k == 2) {                         /* GROOVE: along SECT_ORDER (A, A + fill, A no fill, B ...), stopping */
        v = w->sect;
        to = SECT_ORDER[clampi(sect_rank(v) + (int)e, 0, ROW_NSECT - 1)];
    } else {
        v = w->rep;
        to = clampi(v + (int)e, 1, 8);
    }
    if (to == v)
        return;
    songs_write(1);
    if (ui.page == P_SONG2)
        w->key = (int8_t)to;
    else if (k == 1)
        w->loop = (uint8_t)to;
    else if (k == 2)                             /* (this section's own: the others playing its progression keep
                                                  * theirs) */
        w->sect = (uint8_t)to;
    else if (k == 3)
        w->rep = (uint8_t)to;
    songs_write(0);
}

/* the page buttons (PAGE_BTN, pages.c): always the button's first page; HOME on Home: Song (and from Song's pages,
 * or anywhere else: Home). SELECT, and only SELECT, turns the pages, both ways */
static void arp_open(void);
static int page_button(int b)
{
    for (uint32_t i = 0; i < NPAGE_BTN; i++)
        if (PAGE_BTN[i].btn == b) {
            ui.page = b == B_HOME && ui.page == P_HOME ? P_SONG : PAGE_BTN[i].first;
            ui.touched = -1;
            if (b == B_ARP)
                arp_open();
            return 1;
        }
    return 0;
}
/* ARP before any loop was picked (start-up, no loop playing): the first empty loop, so writing on its grid never
 * overwrites a factory progression by accident; none empty, the last picked. From then on ARP shows app.loop */
static void arp_open(void)
{
    int i;
    if (app.picked || (arr_playing && arr_loop_now >= 0))
        return;
    for (i = 0; i < ARR_LOOPS && sloops.loop[i].bars; i++)
        ;
    if (i < ARR_LOOPS)
        app_loop_set(i);
}
static void page_turn(int d)
{
    int g = page_group(ui.page), f = PAGE_BTN[g].first, n = group_n(g);
    ui.page = (uint8_t)(f + ((ui.page - f + d) % n + n) % n);
    ui.touched = -1;
}

static void slot_style(int s, int to);
static char *pat_name(int st, char *t)           /* "MEMORY 5": a user pattern's place (SAVE + white key 5), as the
                                                  * MEMORY list numbers them (never "P05": P is a progression) */
{
    return itoa_u((uint32_t)st + 1u, cat_s(t, "MEMORY "));
}

/* PLAY from a stop: with a recording armed (a track's or a melody's REC, a new progression's take, REC writing chords,
 * REC on SONG) a bar of count-in first, the click only (the engine's ARR_PLAY_COUNT: arr_pre), the recording live from
 * the band's first beat; else at once */
static void play_start(void)
{
    arr_play(ui.rec_want || arr_recording || ui.take || ui.rec_chords || ui.song_rec ? ARR_PLAY_COUNT : 1);
}
/* the song from row r (PLAY on SONG: row 1; SEL's PLAY FROM ROW: the cursor's): stopped, at once (row 1 with its
 * Intro when on; a recording armed: after a bar of count-in, play_start); while a loop or FREE plays, or the song, from
 * row r at the next bar line */
static void song_play_from(int r)
{
    const song_t *g = csong();
    char t[12];
    if (!g->nrows && !ui.song_rec) {
        say_no("NO SECTIONS", "WHITE KEYS FIRST");
        return;
    }
    if (r >= g->nrows)
        r = 0;
    if (app.mode != ARR_SONG)
        mode_set(ARR_SONG);
    arr_mode_song(g, r);
    ui.row_follow = 1;
    if (arr_playing) {
        itoa_u((uint32_t)r + 1u, cat_s(t, "SECTION "));
        say("NEXT", t);
    } else
        play_start();
}
static void song_rec_toggle(void);
/* REC with a lead track selected (SEQ, EDIT): armed in a song (it records while the song's rows play, from the next bar
 * line, counted in; stopped, from PLAY, which starts at SONG's cursor row: a punch in); stopped in FREE / LOOP, the song
 * (MODE SONG) first; playing a loop or FREE not (leads play only in a song). The song stopping disarms it (ui_frame: the
 * next PLAY would record over the song again) */
static void lead_rec_button(int on)
{
    char a[16];
    if (on && app.mode != ARR_SONG && !arr_playing && csong()->nrows)
        mode_set(ARR_SONG);                      /* stopped: the song it records into (PLAY starts it) */
    if (on && app.mode != ARR_SONG) {
        say_no("MELODIES RECORD", "IN A SONG");
        return;
    }
    arr_record(sel_trk(), on ? ARR_REC_BAR : 0);   /* (playing: a count-in to the next bar line; stopped: from PLAY) */
    ui.rec_want = (uint8_t)on;
    ui.rec_seen = 0;
    if (!on)
        say("RECORD OFF", 0);
    else {
        cat_s(cat_s(a, "RECORD "), TRACK_NAME[sel_trk()]);
        say(a, "INTO THE SONG");                 /* (when: the screen's line, "starts at the next bar") */
    }
}
static void button_down(int b)                   /* PLAY: at once; REC: at its release (button_up) */
{
    switch (b) {
    case B_PLAY:
        if (ui.msg_first)                        /* the section asked for first: now playing */
            ui.msg_until = plat_ms();
        ui.msg_first = 0;
        if (song_page() && !csong()->nrows && !ui.song_rec) {   /* on SONG, no sections: a stop, or nothing starts */
            if (arr_playing)
                arr_play(0);
            else
                say_no("NO SECTIONS", "WHITE KEYS FIRST");
            break;
        }
        if (song_page() && !(arr_playing && app.mode == ARR_SONG)) {   /* on SONG: the song, from row 1 */
            song_play_from(0);
            break;
        }
        if (!arr_playing && app.mode == ARR_SONG) {   /* else SONG from row 1; a lead armed: from SONG's cursor row
                                                       * (punch in: the row its REC screen rings, from its downbeat) */
            arr_mode_song(csong(), app.lead && (arr_recording || ui.rec_want) ? lead_row() : 0);
            ui.row_follow = 1;
        }
        if (arr_playing)
            arr_play(0);                         /* (in the count-in too: cancelled, as a stop) */
        else
            play_start();
        break;
    case B_REC:
    {
        int on = !arr_recording, s = eslot(), r = key_role(), rp = 0;   /* the state asked for (the engine's: a block
                                                                         * later) */
        int st = songs.song[proj.song].style[s];
        char a[24], t[24];
        if (r == KR_CHORDS) {                    /* HOME, LOOP: chords into the loop, or a new loop */
            rec_chords_button();
            break;
        }
        if (song_page()) {                       /* SONG: the rows, from HOME + keys and the mutes */
            song_rec_toggle();
            break;
        }
        if (on && r != KR_TRACK) {               /* REC records what the keys play: a track on SEQ, EDIT */
            say_no("REC", "nothing to record here");
            break;
        }
        if (app.lead) {                          /* a lead track: into the song's rows as they play */
            lead_rec_button(on);
            break;
        }
        if (on)
            slot_own(s);                         /* recording into a style's section: a user pattern first */
        ui.follow_hint = 0;
        if (on && (rp = rec_as_played(s, proj.trk)) == 1)   /* (before the first note) */
            cat_s(cat_s(a, TRACK_NAME[proj.trk]), ": AS PLAYED");
        else if (rp == 2 && follows_told(proj.trk))
            cat_s(cat_s(a, TRACK_NAME[proj.trk]), " FOLLOWS CHORDS");
        else
            cat_s(cat_s(a, "RECORD "), TRACK_NAME[proj.trk]);
        arr_record(proj.trk, on ? ARR_REC_BAR : 0);   /* from the next bar line (stopped: from PLAY) */
        ui.rec_want = (uint8_t)on;
        ui.rec_seen = 0;
        if (!on)
            say("RECORD OFF", 0);
        else if (songs.song[proj.song].style[s] != st) {   /* a new user pattern took the section: "GROOVE A (EDITED)" */
            cat_s(cat_s(t, SECT_NAME[s + 1]), " (edited)");
            upcase(t);
            say(a, 8 + text_w(&FONT_B, a) + 8 + text_w(&FONT_B, t) > 232 ? "(EDITED)" : t);
        } else
            say(a, SECT_NAME[s + 1]);
    }
        break;
    default: break;
    }
}
static void slots_open(int from_list);
static void slots_back(void);
static void button_up(int b)                     /* a tap: released before it was used (a key, a knob, its card) */
{
    if (lst.open && b == PAGE_BTN[page_group(ui.page)].btn && b != B_HOME) {
        ui.ask = 0;                              /* the list's own button: the list goes, the page stays */
        lst.open = 0;
        return;
    }
    if (!lst.open && b == B_EDIT && ui.page == P_NOTES) {   /* Notes: EDIT deletes the selected note */
        ui.ask = 0;
        ne_delete();
        return;
    }
    if (!lst.open && b == B_SEQ && (ui.page == P_PATTERN || ui.page == P_PATSET || ui.page == P_NOTES)) {
        ui.ask = 0;                              /* SEQ on Band: Notes, the note editor; again: Band */
        ui.page = ui.page == P_NOTES ? P_PATTERN : P_NOTES;
        ui.touched = -1;
        return;
    }
    if (b != B_HOME && b != B_SEL && b != B_SAVE && page_button(b)) {   /* another page: the list, a question go */
        ui.ask = 0;
        lst.open = 0;
        return;
    }
    switch (b) {
    case B_REC:                                  /* (on release, at once: holding it shows its card, starts nothing) */
        button_down(B_REC);
        break;
    case B_SEL:                                  /* a question: yes; a list: its row; else the list (SLOTS just after */
        if (ui.ask)                              /* a NO FREE SLOT) */
            ask_end(1);
        else if (lst.open)
            list_sel();
        else if (plat_ms() < ui.slots_until) {
            ui.slots_until = 0;
            slots_open(0);
        } else if (trk_rec_shown() && !app.lead && loop_longer())
            bars_to_loop();                      /* REC's screen: "2-bar pattern . loop 4 bars . SEL: 4 bars" */
        else
            list_open();
        break;
    case B_HOME:                                 /* HOME on release: no; back from a list (SLOTS: to its list); else the page */
        if (ui.ask)
            ask_end(0);
        else if (lst.open && lst.slots)
            slots_back();
        else if (lst.open && lst.bt)
            bt_back();
        else if (lst.open)
            lst.open = 0;
        else
            page_button(B_HOME);
        break;
    case B_SAVE: {
        uint32_t m = ui.msg_until;
        int rc = save_all();
        if (rc != 0)
            say_no("NOT SAVED", "FLASH ERROR");
        else if (ui.msg_until == m)              /* (else what the save said stays: a shared pattern) */
            say("SAVED", 0);
        break;
    }
    case B_OCTDN: case B_OCTUP:
        if (ui.page == P_LOOP || ui.page == P_LOOP2) {   /* the cursor: OCT+ a beat on, OCT- a beat back */
            cursor_move(b == B_OCTUP ? 1 : -1, 1);
            break;
        }
        proj.oct = (int8_t)(proj.oct + (b == B_OCTUP ? 1 : -1));
        proj.oct = proj.oct < -3 ? -3 : proj.oct > 3 ? 3 : proj.oct;
        {
            char t[4];
            t[0] = proj.oct < 0 ? '-' : '+';
            t[1] = (char)('0' + (proj.oct < 0 ? -proj.oct : proj.oct));
            t[2] = 0;
            say("OCTAVE", t);
        }
        mark_dirty();
        break;
    default: break;
    }
}
#define CARD_MS 1000u
static void holds(void)
{
    uint32_t now = plat_ms();
    for (int b = 0; b < NB; b++)                 /* a button held alone, unused: its card (its release does nothing) */
        if (ui.btn == 1u << b && !ui.keys && b != B_HOME && !(ui.btn_used >> b & 1u) && now - ui.btn_t[b] >= CARD_MS) {
            ui.card = (uint8_t)(b + 1);
            ui.btn_used |= 1u << b;
        }
    if ((ui.btn >> B_HOME & 1u) && now - ui.btn_t[B_HOME] >= HOME_HOLD_MS)
        ui.btn_used |= 1u << B_HOME;             /* HOME held to look (the loops, the sections): not a page press */
}

/* another song: recording off, what changed saved (else nothing changes: the takes would be lost), its
 * patterns loaded */
static void song_change(int s)
{
    char t[12];
    int rec = arr_recording;
    arr_record(sel_trk(), 0);
    ui.rec_want = 0;
    if (unsaved() && save_all() != 0) {
        say_no("NOT SAVED", "SONG KEPT");
        if (rec)
            arr_record(sel_trk(), ARR_REC_BAR);  /* as it was */
        return;
    }
    proj.song = (uint8_t)s;
    app.row = 0;
    loops_load();                                /* its own loops (stopped: the engine reads them from the next PLAY) */
    song_load();
    leads_load();
    undo_reset();                                /* undo is the song's: from its load */
    mark_dirty();
    save_all();                                  /* the song picked, kept now: a power-off comes back on it (stopped:
                                                  * the save before already paused nothing that plays) */
    itoa_u((uint32_t)s + 1u, cat_s(t, "SONG S"));
    say(t, 0);
}

/* ------------------------------------------------------ the song's pages --- */
/* the pattern d steps on from st for slot s: the user patterns P01..P16, then the styles by name, each its
 * pattern for that section (Main A's knob: Pop's Main A, Funk's Main A, ...) */
static int style_step(int s, int st, int d)
{
    int si = style_index(st), i = si >= 0 ? ARR_USER_PATTERNS + si : st < ARR_USER_PATTERNS ? st : 0, was = i;
    int top = ARR_USER_PATTERNS + styles_n() - 1;
    i = clampi(i + d, 0, top);
    while (i != was && i < ARR_USER_PATTERNS && (slot_held(i) || pattern_blank(i)))   /* (a slot holding lead notes
                                                  * or loops, or nothing: passed over; your grooves only) */
        i = i + (d > 0 ? 1 : -1) < 0 ? was : i + (d > 0 ? 1 : -1);
    return i < ARR_USER_PATTERNS ? i : style_number(i - ARR_USER_PATTERNS, s);
}
/* a slot's pattern changed to pattern `to` (a user pattern or a style's section; the STYLE pages', the
 * Pattern page's PRESETS); its changes saved first (stopped), or refused while playing (a save pauses the
 * audio) */
static void slot_style(int s, int to)
{
    int st = songs.song[proj.song].style[s], main_a = songs.song[proj.song].style[SEC_A - 1], a;
    char t[24];
    if (to == st)
        return;
    if (to >= ARR_BANK0 && bank_get((to - ARR_BANK0) / ARR_NSECT) < 0)
        return;                                  /* missing or damaged (said): nothing changes */
    if (slot_unsaved(s)) {
        if (arr_playing) {
            say_no("UNSAVED", "SAVE FIRST");
            return;
        }
        if (save_all() != 0) {
            say_no("NOT SAVED", "GROOVE KEPT");
            return;
        }
    }
    if (st >= ARR_USER_PATTERNS && to < ARR_USER_PATTERNS)
        uj_pat_touch(s);                         /* (undo: a user pattern picked for a style's section: its notes kept) */
    songs.song[proj.song].style[s] = (uint16_t)to;
    app.songs_dirty = 1;
    app.chg++;
    slot_load(s, to);
    if (to >= ARR_BANK0 && one_bank_style(&songs.song[proj.song], (to - ARR_BANK0) / ARR_NSECT))
        for (int j = 0; j < ARR_NSECT; j++)      /* the song's other QY70 sections: this style's now */
            if (j != s && songs.song[proj.song].style[j] >= ARR_BANK0 && app.slot_buf[j] != app.slot_buf[s])
                slot_load(j, songs.song[proj.song].style[j]);
    song_style_derive(&songs.song[proj.song]);   /* the song's style: its sections' (Main A's first) */
    a = songs.song[proj.song].style[SEC_A - 1];
    if (a != main_a && style_index(a) >= 0)      /* another style: its tempo, unless the song's was set by hand */
        style_tempo_follow(style_index(a));
    style_name(to, t);
    say(SECT_NAME[s + 1], t);
}
/* a song plays one QY70 bank style at a time (the app keeps one decoded, and one more for a switch): its sections
 * of another bank style become style b's same section. 1: one changed */
static int one_bank_style(song_t *g, int b)
{
    int changed = 0;
    for (int j = 0; j < ARR_NSECT; j++)
        if (g->style[j] >= ARR_BANK0 && (g->style[j] - ARR_BANK0) / ARR_NSECT != b) {
            g->style[j] = (uint16_t)(ARR_BANK0 + ARR_NSECT * b + j);
            changed = 1;
        }
    return changed;
}
/* the QY70 bank written (bank_rx.c) or loaded (the simulator): mounted again, the song's patterns again */
void app_bank_changed(void)
{
    if (ts.on) {                                 /* (a test session: ended, everything the user's again) */
        app_test(0);
        return;
    }
    for (int s = 0; s < ARR_NSECT; s++)          /* no slot plays a decoded style: both buffers free */
        if (app.slot_buf[s] >= 0) {
            pattern_empty(&scratch);
            arr_load_pattern(s, &scratch);
            app.slot_buf[s] = -1;
        }
    qbuf[0].index = qbuf[1].index = -1;
    qb_mount();
    song_load();
    undo_reset();
}
/* the factory styles came (the installer wrote the resource region) or went: the song's sections that play a style
 * loaded again (stopped: the write is refused while playing; what is unsaved saved first) */
void app_styles_changed(void)
{
    app_flush();
    song_load();
    undo_reset();
}
/* a restore over USB (backup.c) wrote the project, the songs and the slots: all of it from the flash again, as at
 * power-on (stopped: the restore is refused while playing) */
void app_restored(void)
{
    ts_set(0);                                   /* (a test session's RAM objects gone: the restored ones) */
    project_load();
    project_apply();
    app_start();
    ui_init();
}
/* a test session (tools/polly_remote.py run --fresh; mirror.c's remote op 5; project.c's ts): on (1), stopped only,
 * the user's unsaved changes saved first (to the flash, as the autosave would), then everything as at the power-on of
 * a blank FM-1 (no project, songs, slots or QY70 bank), loaded from RAM, the flash never written while it lasts (the
 * header says TEST); on again: blank again. Off (0: asked, mirroring off, a restore): stopped, its RAM objects dropped,
 * the user's own loaded again. 1 done, 0 refused (playing, recording, or the unsaved changes not saved) */
int app_test(int on)
{
    if (on) {
        if (arr_playing || arr_recording || ui.take || ui.song_rec || ui.rec_chords)
            return 0;
        if (!ts.on && unsaved() && save_all() != 0)
            return 0;
        ts_set(1);
    } else {
        if (!ts.on)
            return 1;
        ts_set(0);
        if (arr_playing)
            arr_play(0);
    }
    gm_panic();
    project_load();
    project_apply();
    app_start();
    ui_init();
    return 1;
}
int app_testing(void) { return ts.on; }
/* a backup over USB: stopped, what is not saved yet saved first (the flash is what it sends); the autosave held
 * while it streams (its objects as they were when it started) */
static uint8_t save_hold;
void app_flush(void)
{
    if (!arr_playing && unsaved() && save_all() == 0)
        app.save_err = 0;
}
void app_hold_saves(int on) { save_hold = (uint8_t)(on != 0); }
static void style_all(int n);
static void ask2(const char *q, void (*yes)(void), void (*no)(void), const char *foot);
#define YOURS_ASK_MS 900u                        /* a style picked: its grooves (edited) asked about after the knob rests */
static int grooves_yours(void)                   /* the song's sections playing your copy (a user pattern) */
{
    int n = 0;
    for (int s = 0; s < ARR_NSECT; s++)
        n += csong()->style[s] < ARR_USER_PATTERNS;
    return n;
}
/* the Style knob (HOME's KNOB 1; the STYLE pages' KNOB 4, PRESETS there): d styles on from the
 * song's (a QY70 style with no bank: from the first) */
static void style_turn(int d)
{
    int i = style_index(songs.song[proj.song].sty);
    int n = clampi((i < 0 ? -1 : i) + d, 0, styles_n() - 1);
    if (n != i)
        style_all(n);
}

/* the song's style becomes style n (0..styles_n()-1): the sections playing a style's pattern play n's now; a
 * section on a user pattern (recorded into, edited) keeps it (the lists' BACK TO STYLE puts it back). Never a
 * save: a style's section has nothing unsaved (its first change gives it a user pattern) */
static void style_all(int n)
{
    song_t *g = &songs.song[proj.song];
    if (style_bank(n) && bank_get(n - arr_styles()) < 0)
        return;                                  /* a damaged QY70 style (said): nothing changes */
    undo_hint("STYLE");
    for (int s = 0; s < ARR_NSECT; s++)
        if (g->style[s] >= ARR_USER_PATTERNS)
            slot_style(s, style_number(n, s));
    g->sty = (uint16_t)style_number(n, 0);       /* (also with every section on a user pattern) */
    app.songs_dirty = 1;
    app.chg++;
    app.gen++;
    style_tempo_follow(n);                       /* its tempo, unless the song's was set by hand */
    if ((g->flags & SONG_F_TEMPO) && style_tempo(n) != g->tempo) {
        char a[24], b[24];                       /* "TEMPO KEPT 84" "(HOUSE 122)" (a long name: "(STYLE 122)"); SEL's
                                                  * first action on Home takes the style's */
        itoa_u(g->tempo, cat_s(a, "TEMPO KEPT "));
        cat_s(itoa_u((uint32_t)style_tempo(n), cat_s(cat_s(cat_s(b, "("), style_label(n)), " ")), ")");
        upcase(b);
        if (8 + text_w(&FONT_B, a) + 8 + text_w(&FONT_B, b) > 232)
            cat_s(itoa_u((uint32_t)style_tempo(n), cat_s(b, "(STYLE ")), ")");
        say(a, b);
    } else if (!style_bank(n) && !arr_styles_there())
        say("STYLES MISSING", "INSTALL AGAIN");  /* (the resource region not written: the name, no notes) */
    else
        say(style_bank(n) ? "QY70 STYLE" : "STYLE", style_label(n));
    ui.yours_t = grooves_yours() ? plat_ms() + YOURS_ASK_MS : 0u;
}
/* the song's tempo back to its style's (SEL's STYLE TEMPO on Home): a style picked brings its tempo again */
static void act_style_tempo(void)
{
    song_t *g = csong();
    int i = song_style();
    char a[16];
    if (i < 0)
        return;
    undo_hint("TEMPO");
    g->flags &= (uint8_t)~SONG_F_TEMPO;
    set_tempo(style_tempo(i));
    app.songs_dirty = 1;
    itoa_u(g->tempo, cat_s(a, "TEMPO "));
    say(a, "THE STYLE'S");
}
/* the grooves (edited) of a style just picked: asked once the knob rests (YOURS_ASK_MS), on Home or Style, nothing else
 * open: "2 GROOVES ARE YOURS: KEEP THEM?" SEL keeps them, HOME puts the style's back (BACK TO STYLE: your copies stay in
 * memory) */
static void do_grooves_style(void)
{
    const song_t *g = csong();
    int i = song_style(), n = 0;
    char b[24];
    if (i < 0)
        return;
    edits_flush();
    undo_hint("BACK TO STYLE");
    for (int s = 0; s < ARR_NSECT; s++)
        if (g->style[s] < ARR_USER_PATTERNS) {
            slot_style(s, style_number(i, s));   /* (saved first; refused while playing with changes unsaved: said) */
            n += g->style[s] >= ARR_USER_PATTERNS;
        }
    if (n) {
        cat_s(cat_s(b, style_label(i)), "'S");
        say(n > 1 ? "GROOVES BACK TO" : "GROOVE BACK TO", b);
    }
}
static void do_grooves_keep(void) { say("GROOVES KEPT", "(EDITED)"); }
static void yours_poll(void)
{
    static char q[40], foot[32];
    int n = grooves_yours(), one = 0, i = song_style();
    if (!ui.yours_t || (int32_t)(plat_ms() - ui.yours_t) < 0)
        return;
    ui.yours_t = 0;
    if (!n || i < 0 || ui.ask || lst.open || ui.card || home_shown() ||
        !(ui.page == P_HOME || ui.page == P_STYLE || ui.page == P_STYLE2))
        return;                                  /* (the Style knob's value says "(edited)" anyway) */
    for (int s = 0; s < ARR_NSECT; s++)
        if (csong()->style[s] < ARR_USER_PATTERNS)
            one = s;
    if (n == 1)
        cat_s(cat_s(cat_s(q, "KEEP YOUR EDITED "), SECT_NAME[one + 1]), "?");
    else
        cat_s(itoa_u((uint32_t)n, cat_s(q, "KEEP YOUR ")), " EDITED GROOVES?");
    upcase(q);
    cat_s(cat_s(cat_s(foot, "SEL keep|HOME use "), style_label(i)), "'s");
    ask2(q, do_grooves_keep, do_grooves_style, foot);
}
/* another song, d on (PRESETS with HOME held); while playing it waits for the stop (a
 * save, a flash write, would pause the audio) */
static void song_pick(int d)
{
    int s = (app.song_pend ? app.song_pend - 1 : proj.song) + (d > 0 ? 1 : -1);
    char t[12];
    if (s < 0 || s >= ARR_SONGS)
        return;
    if (arr_playing) {
        app.song_pend = (uint8_t)(s == proj.song ? 0 : s + 1);
        itoa_u((uint32_t)s + 1u, cat_s(t, "SONG S"));
        say(t, s == proj.song ? "stays" : "when you stop");
    } else
        song_change(s);
}
/* the other pages' knobs: STYLE (three sections a page, KNOB 4 the style), Setup (SONG, LOOP: their screens) */
static void song_page_knob(int k, int32_t e)
{
    song_t *g = csong();
    int d = e > 0 ? 1 : -1;
    switch (ui.page) {
    case P_SONG: case P_SONG2: case P_SONG3:
        song_knob(k, e);
        break;
    case P_STYLE: case P_STYLE2: {
        int first = ui.page == P_STYLE2 ? 3 : 0;
        if (k < 3)
            slot_style(first + k, style_step(first + k, g->style[first + k], accel(EN_K1 + k, e)));
        else
            style_turn(accel(EN_K4, e));
        break;
    }
    case P_SETUP: {                              /* (a turn that changes nothing: nothing to save) */
        uint32_t was = (uint32_t)proj.clock | (uint32_t)proj.mout << 8 | (uint32_t)proj.leds << 16 | (uint32_t)proj.click << 24;
        if (k == 0)
            proj.clock = (uint8_t)(d > 0);
        else if (k == 1) {
            proj.mout = (uint8_t)(d > 0);
            arr_midi_out_on(proj.mout);
        } else if (k == 2)
            proj.leds = (uint8_t)clampi(proj.leds + d, 0, 2);
        else
            proj.click = (uint8_t)clampi(proj.click + d, ARR_CLICK_OFF, ARR_CLICK_ON);
        if (was != ((uint32_t)proj.clock | (uint32_t)proj.mout << 8 | (uint32_t)proj.leds << 16 | (uint32_t)proj.click << 24))
            mark_dirty();
        break;
    }
    case P_LOOP: {                               /* BAR, BEAT (the cursor), ROOT, TYPE ("·" one below maj) */
        loop_t *l = &sloops.loop[app.loop % ARR_LOOPS];
        int bpb = l->beats ? l->beats : 4, m = cursor_max(), bar = app.cbeat / bpb, p = app.cbeat % bpb;
        if (k == 0)                              /* BAR: the beat kept (clamped: one past the end, its first) */
            bar = clampi(bar + accel(EN_K1, e), 0, m / bpb);
        else if (k == 1)
            p = clampi(p + accel(EN_K2, e), 0, bpb - 1);
        else {
            chord_turn(k == 2 ? 0 : 1, d);
            break;
        }
        app.cbeat = (uint8_t)(bar * bpb + p > m ? m : bar * bpb + p);
        break;
    }
    case P_LOOP2: {                              /* LENGTH, BEATS ("LENGTH 9: 64 BEATS MAX" when it shrank), BASS, NAME */
        loop_t *l = &sloops.loop[app.loop % ARR_LOOPS];
        int bpb = l->beats ? l->beats : 4, step = accel(EN_K1 + k, e);
        if (k <= 1) {                            /* the chords that no longer fit: hidden while here (prog_keep) */
            loop_keep_t *kp = prog_keep();
            int hid = loop_hidden(l, kp), bar = app.cbeat / bpb, p = app.cbeat % bpb, to, asked;
            char a[16];
            if (k == 0) {
                to = clampi((l->bars ? l->bars : 1) + step, 1, loop_max_bars(bpb));
                if (to == l->bars)
                    break;
                songs_write(1);
                loop_relayout(l, kp, to, bpb);
                songs_write(0);
            } else {
                to = clampi(bpb + step, 2, 7);
                if (to == bpb)
                    break;
                songs_write(1);
                loop_relayout(l, kp, -1, to);
                songs_write(0);
                app.cbeat = (uint8_t)(bar * to + (p < to ? p : to - 1));   /* the cursor in its bar too */
            }
            ui.wrote_t = 0;                      /* (a chord just written: its beat may be another now) */
            asked = kp->bars;
            if (k == 1 && l->bars < asked) {
                itoa_u((uint32_t)l->bars, cat_s(a, "LENGTH "));
                cat_s(a, ":");
                say_no(a, "64 BEATS MAX");
            } else if (loop_hidden(l, kp) > hid) {
                cat_s(itoa_u((uint32_t)loop_hidden(l, kp), a), loop_hidden(l, kp) > 1 ? " CHORDS HIDDEN" : " CHORD HIDDEN");
                say(a, "BACK IF IT GROWS");
            }
        } else if (k == 2) {
            chord_turn(2, d);
            break;
        } else {
            int idx = ((loop_name_index(l) + step) % (NLOOP_NAMES + 1) + NLOOP_NAMES + 1) % (NLOOP_NAMES + 1);
            songs_write(1);
            loop_set_name_preset(l, app.loop % ARR_LOOPS, idx);
            songs_write(0);
        }
        cursor_clamp();                          /* shorter: the cursor back in (a ROOT turn past it would grow it) */
        break;
    }
    default: break;
    }
}
/* Copy song: the target plays the same styles' sections; each user pattern of the source is copied into a user
 * pattern of the target's own: the target's own one in that section when no other song plays it, else a blank
 * one no other song plays (pattern_blank: one with notes is never taken); -1: none left */
static int copy_patterns_pick(int to, uint16_t *st)
{
    const song_t *g = csong(), *d = &songs.song[to];
    uint32_t other = 0, taken = 0;
    for (int n = 0; n < ARR_SONGS; n++)          /* the user patterns the songs but the target play */
        for (int j = 0; j < ARR_NSECT && n != to; j++)
            if (songs.song[n].style[j] < ARR_USER_PATTERNS)
                other |= 1u << songs.song[n].style[j];
    for (int i = 0; i < ARR_NSECT; i++) {
        int pick = -1;
        st[i] = g->style[i];
        if (g->style[i] >= ARR_USER_PATTERNS)
            continue;                            /* a style's section: the same */
        if (d->style[i] < ARR_USER_PATTERNS && !((other | taken) >> d->style[i] & 1u))
            pick = d->style[i];
        for (int p = 0; p < ARR_USER_PATTERNS && pick < 0; p++)
            if (!((other | taken) >> p & 1u) && pattern_blank(p))
                pick = p;
        if (pick < 0)
            return -1;
        st[i] = (uint16_t)pick;
        taken |= 1u << pick;
    }
    return 0;
}
/* ------------------------------------------------------- the actions --- */
/* a question in the header (an action that loses notes or chords): SEL yes (yes() runs, the list closes), HOME no */
static void ask(const char *q, void (*yes)(void))
{
    uint32_t i;
    for (i = 0; i < sizeof ui.ask_q - 1u && q[i]; i++)
        ui.ask_q[i] = q[i];
    ui.ask_q[i] = 0;
    ui.ask = 1;
    ui.ask_yes = yes;
    ui.ask_no = 0;
    ui.ask_foot = 0;
    ui.msg_until = plat_ms();                    /* the footer says SEL: YES, HOME: NO at once (not a message before) */
}
/* a question with two answers that both do something: SEL yes(), HOME no(); the footer's words foot ("SEL keep|HOME
 * ...": kept by the caller). Gone another way (a page button): neither */
static void ask2(const char *q, void (*yes)(void), void (*no)(void), const char *foot)
{
    ask(q, yes);
    ui.ask_no = no;
    ui.ask_foot = foot;
}
static void ask_end(int yes)
{
    void (*f)(void) = ui.ask_yes, (*n)(void) = ui.ask_no;
    ui.ask = 0;
    ui.ask_yes = 0;
    ui.ask_no = 0;
    ui.ask_foot = 0;
    if (yes) {
        lst.open = 0;
        if (f)
            f();
    } else if (n)
        n();
}
static char *loop_name_l(int i, char *t) { return itoa_u((uint32_t)i + 1u, cat_s(t, "P")); }   /* "P3" */
/* "WORDS P3?" */
static void ask_loop(const char *what, int i, void (*yes)(void))
{
    char q[32];
    cat_s(loop_name_l(i, cat_s(q, what)), "?");
    ask(q, yes);
}

/* LOAD PROGRESSION: one of the 16 factory progressions into the loop (its name too) */
static void do_load_prog(void)
{
    int t = ui.tgt.prog % NTEMPLATES, l = ui.tgt.loop % ARR_LOOPS;
    char a[16], b[16];
    loop_name_l(l, cat_s(b, "LOAD "));
    undo_hint(b);
    songs_write(1);
    loop_from_template(&sloops.loop[l], t);
    songs_write(0);
    loop_name_l(l, cat_s(b, "INTO "));
    cat_s(a, TEMPLATES[t].name);
    say(upcase(a), b);
}
static void act_load_progression(void)
{
    char q[32];
    if (!sloops.loop[ui.tgt.loop].bars) {
        do_load_prog();
        return;
    }
    cat_s(cat_s(cat_s(q, "LOAD "), TEMPLATES[ui.tgt.prog % NTEMPLATES].name), " INTO ");
    upcase(q);
    ask_loop(q, ui.tgt.loop, do_load_prog);
}
static void do_clear_loop(void)
{
    char t[8];
    int l = ui.tgt.loop % ARR_LOOPS;
    undo_hint("CLEAR PROG");
    songs_write(1);
    loop_clear(&sloops.loop[l], l);
    songs_write(0);
    loop_name_l(l, t);
    say("CLEARED", t);
}
static void act_clear_loop(void)
{
    char t[8];
    if (!sloops.loop[ui.tgt.loop].bars) {
        loop_name_l(ui.tgt.loop, t);
        say_no(t, "IS EMPTY");
    } else
        ask_loop("CLEAR ", ui.tgt.loop, do_clear_loop);
}
/* INSERT ROW, DELETE ROW: at the SONG screen's row (row: app.row, or the one a question asked about); stopped only (the
 * rows after the one playing would move). A row with lead notes asks first ("ROW 3 HAS LEAD NOTES: DELETE?") */
static int row_change(int ins, int row)
{
    song_t *g = csong();
    if (arr_playing) {
        say_no(ins ? "INSERT SECTION" : "DELETE SECTION", "STOP FIRST");
        return -1;
    }
    if (ins && g->nrows >= ARR_ROWS) {
        say_no("SONG FULL", "32 SECTIONS");
        return -1;
    }
    if (!ins && row >= g->nrows) {
        say_no("DELETE SECTION", "NONE HERE");
        return -1;
    }
    return 0;
}
static void row_do(int ins, int row);
static void do_delete_row(void);
/* ---- the sections marked to go (the Song page's PROG "-": ui.row_marks, bit r row r; RAM only). The song passes
 * over them while they are marked (arr_rows_skip: heard at once); leaving the Song pages deletes them all, as one
 * undo step, playing or not (the engine renumbers the row playing: arr_rows_deleted); with melody notes in any, it
 * asks once (no: all kept, unmarked). Rows that move under them (INSERT / DELETE SECTION) move them; a song loaded,
 * an undo, a restore drop them */
static uint32_t marks_now(void)                  /* (the rows there are) */
{
    int n = csong()->nrows;
    return ui.row_marks & (n >= 32 ? ~0u : (1u << n) - 1u);
}
static void marks_keep(void)                     /* (the question's no, or no answer: all kept) */
{
    ui.row_marks = 0;
    ui.marks_asked = 0;
}
static void do_marks_go(void)
{
    song_t *g = csong();
    uint32_t m = marks_now();
    int cur = app.row, n = 0, last = 0, before = leads.n;
    char t[16];
    marks_keep();
    if (!m)
        return;
    undo_commit();                               /* (what came before: its own step) */
    undo_hint("REMOVE SECTION");
    songs_write(1);                              /* (the rows, their lead notes and the engine's row: one write) */
    for (int r = g->nrows - 1; r >= 0; r--)
        if (m >> r & 1u) {
            row_delete(g, r);
            leads_row_delete(&leads, r);         /* (its notes go) */
            if (cur > r)
                cur--;
            n++;
            last = r;
        }
    leads.gen++;
    arr_rows_deleted(m);
    arr_rows_skip(0);
    ui.marks_sent = 0;
    songs_write(0);
    if (before)
        lead_changed(0, before);
    undo_commit();                               /* (one step: all of them) */
    app.row = (uint8_t)(cur < g->nrows ? cur : g->nrows);
    if (n > 1)
        cat_s(itoa_u((uint32_t)n, t), " SECTIONS");
    else
        itoa_u((uint32_t)last + 1u, cat_s(t, "SECTION "));
    say("REMOVED", t);
}
/* each frame: the marks to the engine; the Song pages left: the marked sections go (asked first when one has melody
 * notes; another question showing: after it) */
static void marks_poll(void)
{
    uint32_t m = marks_now();
    ui.row_marks = m;                            /* (rows gone another way, CLEAR SECTIONS: their marks with them) */
    if (m != ui.marks_sent) {
        arr_rows_skip(m);
        ui.marks_sent = m;
    }
    if (ui.marks_asked) {                        /* asked: answered (it ran) or gone another way (kept) */
        if (!(ui.ask && ui.ask_yes == do_marks_go))
            marks_keep();
        return;
    }
    if (!m || song_page() || ui.ask)
        return;
    {
        int n = 0, r1 = 0, mel = 0;
        for (int r = 0; r < ARR_ROWS; r++)
            if (m >> r & 1u) {
                if (!n++)
                    r1 = r;
                mel |= leads_count(&leads, r, -1) > 0;
            }
        if (mel) {                               /* "REMOVE SECTION 3 AND MELODY?", "REMOVE 2 SECTIONS AND MELODY?"
                                                  * (bold in the header, whatever the numbers) */
            char q[48];
            if (n > 1)
                cat_s(itoa_u((uint32_t)n, cat_s(q, "REMOVE ")), " SECTIONS AND MELODY?");
            else
                cat_s(itoa_u((uint32_t)r1 + 1u, cat_s(q, "REMOVE SECTION ")), " AND MELODY?");
            ask2(q, do_marks_go, marks_keep, 0);
            ui.marks_asked = 1;
            return;
        }
    }
    do_marks_go();
}
/* rows moving under the marks: inserted at r (the marks from r one down), deleted at r (r's gone, the ones after up) */
static void marks_insert(int r)
{
    uint32_t lo = r >= 32 ? ui.row_marks : ui.row_marks & ((1u << r) - 1u);
    ui.row_marks = lo | (ui.row_marks & ~lo) << 1;
}
static void marks_delete(int r)
{
    uint32_t lo = r >= 32 ? ui.row_marks : ui.row_marks & ((1u << r) - 1u);
    ui.row_marks = lo | (r >= 31 ? 0u : ui.row_marks >> (r + 1) << r);
}
static void do_delete_row(void)
{
    if (row_change(0, ui.tgt.lrow) == 0)
        row_do(0, ui.tgt.lrow);
}
static void act_row(int ins)
{
    char q[48];
    if (row_change(ins, app.row) != 0)
        return;
    if (!ins && leads_count(&leads, app.row, -1)) {
        ui.tgt.lrow = app.row;
        cat_s(itoa_u(app.row + 1u, cat_s(q, "SECTION ")), " HAS MELODY NOTES: DELETE?");
        ask(q, do_delete_row);
        return;
    }
    row_do(ins, app.row);
}
static void row_do(int ins, int row)
{
    song_t *g = csong();
    char t[16];
    itoa_u((uint32_t)row + 1u, cat_s(t, "SECTION "));
    undo_hint(ins ? "INSERT SECTION" : "DELETE SECTION");
    {
        int r = ins ? (row > g->nrows ? g->nrows : row) : row, before = leads.n;
        songs_write(1);                          /* (the rows and the lead notes in one write: their rows move together) */
        if (ins) {
            row_insert(g, r);
            leads_row_insert(&leads, r);         /* (the copied row gets no lead notes) */
            marks_insert(r);                     /* (the copy unmarked: a section to keep) */
        } else {
            row_delete(g, r);
            leads_row_delete(&leads, r);         /* (its notes go) */
            marks_delete(r);
        }
        arr_rows_skip(ui.marks_sent = marks_now());   /* (the marks with the rows, in the same write) */
        leads.gen++;
        songs_write(0);
        if (before)
            lead_changed(0, before);
    }
    if (app.row >= ARR_ROWS || (!ins && app.row && app.row >= g->nrows))
        app.row = (uint8_t)(g->nrows ? g->nrows - 1 : 0);
    song_anim(row, ins ? 1 : -1);
    say(ins ? "INSERTED" : "DELETED", t);
}
/* CLEAR SECTIONS (was CLEAR SONG): its rows and settings, and the melodies with the rows (its patterns, style, tempo,
 * transpose and mutes kept, the loops too; NEW SONG: all of it) */
static void do_clear_song(void)
{
    song_t *g = csong();
    uint8_t mute = g->mute, tempo = g->tempo, fl = g->flags;
    int8_t xp = g->transpose;
    int before = leads.n;
    undo_hint("CLEAR SECTIONS");
    songs_write(1);                              /* (the engine may be playing its rows) */
    loops_song_clear(g);                         /* (its style and its leads' sounds kept) */
    leads_erase(&leads, -1, -1);                 /* the lead notes go with their rows */
    leads.gen++;
    g->mute = mute;
    g->tempo = tempo;
    g->flags = fl;                               /* (a tempo set by hand stays the song's) */
    g->transpose = xp;
    songs_write(0);
    if (before)
        lead_changed(0, before);
    app.row = 0;
    say("CLEARED", "SECTIONS");
}
static void act_clear_song(void)
{
    char q[24];
    if (!csong()->nrows) {
        do_clear_song();
        return;
    }
    cat_s(itoa_u(proj.song + 1u, cat_s(q, "CLEAR S")), "'S SECTIONS?");
    ask(q, do_clear_song);
}
/* NEW SONG: the song as on a new FM-1 (song_default): no sections, no melodies (their sounds the defaults), the
 * factory progressions, the first style in all six sections at its tempo (set by hand no more), transpose 0, nothing
 * muted, Intro and Ending on, stop at the end; Free, P1 picked (none yet: ARP opens on the first empty). The grooves
 * (edited) it played stay in Memory as they were saved (any song can pick them again; MEMORY frees them): the song
 * only stops playing them, so it is one undo step (undo loads them back), never a flash erase. Stopped only (every
 * section loads its pattern); what is unsaved is saved first, so nothing of the song before is lost for undo */
static void do_new_song(void)
{
    song_t *g = csong();
    int before = leads.n;
    char t[8];
    if (arr_playing) {                           /* (PLAY during the question) */
        say_no("NEW SONG", "STOP FIRST");
        return;
    }
    arr_record(sel_trk(), 0);                    /* a recording armed: off (what it records into goes) */
    ui.rec_want = ui.rec_seen = 0;
    if (unsaved() && save_all() != 0) {
        say_no("NOT SAVED", "SONG KEPT");
        return;
    }
    undo_hint("NEW SONG");
    songs_write(1);                              /* (the rows, the loops and the lead notes in one write) */
    song_default(g, proj.song);
    loops_default(sloops.loop);
    leads_erase(&leads, -1, -1);
    leads.gen++;
    songs_write(0);
    if (before)
        lead_changed(0, before);                 /* (the parts emptied: their slots let go at the save) */
    lead_sounds_sync();
    app.row = 0;
    app_loop_set(0);
    app.picked = 0;
    mode_set(ARR_FREE);
    song_load();                                 /* the style's six sections, its tempo, transpose 0, the mutes */
    undo_commit();                               /* (one step: all of it) */
    itoa_u(proj.song + 1u, cat_s(t, "S"));
    say("NEW SONG", t);
}
static void act_new_song(void)
{
    char q[32];
    if (arr_playing) {                           /* every section loads its pattern: stopped */
        say_no("NEW SONG", "STOP FIRST");
        return;
    }
    cat_s(itoa_u(proj.song + 1u, cat_s(q, "NEW SONG: CLEAR ALL OF S")), "?");
    ask(q, do_new_song);
}
/* COPY SONG TO: the song (its rows, settings, styles, loops) into another; its user patterns into ones of the
 * target's; its loops packed into the target's room in the songs (the songs saved at once, then a slot the target's
 * had let go); when they do not fit there, into the target's slot (or a free one) */
static void do_copy_song(void)
{
    song_t *g = csong();
    int to = ui.tgt.song % ARR_SONGS, fits = project_loops_fit(&songs, to, sloops.loop);
    song_t *d = &songs.song[to];
    uint16_t st[ARR_NSECT];
    uint32_t mine = slots_reserved();
    int8_t lp = -1;
    char a[16];
    if (arr_playing) {                           /* (PLAY during the question) a flash write pauses the audio */
        say_no("COPY", "STOP FIRST");
        return;
    }
    edits_flush();
    if (copy_patterns_pick(to, st) != 0) {
        say_noslot("NOT COPIED", "MEMORY FULL");
        return;
    }
    for (int i = 0; i < ARR_NSECT; i++)
        if (st[i] < ARR_USER_PATTERNS)
            mine |= 1u << st[i];
    if (!fits && (lp = (int8_t)project_loops_slot(to)) < 0 &&
        (lp = (int8_t)project_slot_free(&songs, mine, &scratch)) < 0) {   /* the loops' slot: the target's, else free */
        say_noslot("NOT COPIED", "MEMORY FULL");
        return;
    }
    for (int i = 0; i < ARR_NSECT; i++) {        /* the patterns' contents, as they play now; the song after */
        if (st[i] >= ARR_USER_PATTERNS)
            continue;
        arr_pattern_copy(i, &scratch);
        if (project_pattern_save(st[i], &scratch) != 0) {
            say_no("FLASH ERROR", "song unchanged");
            return;
        }
    }
    if (project_leads_free(to) != 0) {          /* the target's lead notes go with its rows (the source's: not copied) */
        say_no("FLASH ERROR", "song unchanged");
        return;
    }
    if (project_loops_store(&songs, to, &sloops, &lp) < 0) {   /* (into songs: saved below; a slot: written now) */
        say_no("FLASH ERROR", "song unchanged");    /* (the header in RAM says `to` now: the song's next save sets it back) */
        return;
    }
    songs_write(1);                             /* (not the song playing: no need, but every row write goes so) */
    *d = *g;
    memcpy(d->style, st, sizeof st);
    songs_write(0);
    if (project_songs_save(&songs) == 0) {       /* the target's loops are the songs' now: a slot it had let go */
        app.songs_dirty = 0;
        project_loops_tidy(&songs);
    }
    itoa_u((uint32_t)to + 1u, cat_s(itoa_u(proj.song + 1u, cat_s(a, "S")), " > S"));
    say(a, "copied");
}
static void act_copy_song(void)
{
    int to = ui.tgt.song % ARR_SONGS;
    char q[20];
    if (to == proj.song) {
        say_no("COPY", "SAME SONG");
        return;
    }
    if (arr_playing) {                           /* it writes patterns: a flash write pauses the audio */
        say_no("COPY", "STOP FIRST");
        return;
    }
    if (!songs.song[to].nrows) {
        do_copy_song();
        return;
    }
    cat_s(itoa_u((uint32_t)to + 1u, cat_s(q, "REPLACE SONG ")), "?");
    ask(q, do_copy_song);
}
/* ERASE LD1 IN ROW n (the row playing, else SONG's cursor), ERASE LD1 (the whole song's): the lead's notes, asked
 * first. tgt.lrow 255: every row */
static void lead_erase_what(char *t)            /* "M1 IN SECTION 3", "M1" */
{
    char *e = cat_s(t, TRACK_NAME[ARR_LD1 + ui.tgt.ltrk % ARR_LEADS]);
    if (ui.tgt.lrow != 255u)
        itoa_u(ui.tgt.lrow + 1u, cat_s(e, " IN SECTION "));
}
static void do_erase_lead(void)
{
    int before = leads.n, n;
    char t[24];
    cat_s(cat_s(t, "CLEAR "), TRACK_NAME[ARR_LD1 + ui.tgt.ltrk % ARR_LEADS]);
    undo_hint(t);
    lead_write(1);
    n = leads_erase(&leads, ui.tgt.lrow == 255u ? -1 : ui.tgt.lrow, ui.tgt.ltrk % ARR_LEADS);
    lead_write(0);
    if (n)
        lead_changed(0, before);
    lead_erase_what(t);
    say("CLEARED", t);
}
static void act_erase_lead(int in_row)
{
    char q[32], t[24];
    ui.tgt.ltrk = (uint8_t)((app.lead ? app.lead - 1 : 0) % ARR_LEADS);
    ui.tgt.lrow = (uint8_t)(in_row ? lead_row() : 255);
    lead_erase_what(t);
    if (!leads_count(&leads, in_row ? ui.tgt.lrow : -1, ui.tgt.ltrk)) {
        say_no(t, "HAS NO NOTES");
        return;
    }
    cat_s(cat_s(cat_s(q, "CLEAR "), t), "?");
    ask(q, do_erase_lead);
}
/* ERASE TRACK: the selected track's notes in the pattern playing (a style's section: a user pattern first) */
static void do_erase_track(void)
{
    int t = ui.tgt.trk & 7;
    if (eslot() != ui.tgt.slot) {                /* the engine erases in the section playing: another now */
        say_no("NOT CLEARED", "GROOVE CHANGED");
        return;
    }
    char h[16];
    edits_flush();
    cat_s(cat_s(h, "CLEAR "), TRACK_NAME[t]);
    undo_hint(h);
    slot_own(ui.tgt.slot);
    arr_erase_track(t);
    say("CLEARED", TRACK_NAME[t]);
}
static void act_erase_track(void)
{
    char q[16];
    int t = ui.tgt.trk & 7;
    arr_pattern_copy(ui.tgt.slot, &scratch);
    if (!scratch.trk[t].count) {
        say_no(TRACK_NAME[t], "HAS NO NOTES");
        return;
    }
    cat_s(cat_s(cat_s(q, "CLEAR "), TRACK_NAME[t]), "?");
    ask(q, do_erase_track);
}
/* CLEAR PATTERN: every note gone, its sounds kept */
static void do_clear_pattern(void)
{
    int s = ui.tgt.slot % ARR_NSECT;
    char h[16];
    edits_flush();
    cat_s(cat_s(h, "CLEAR "), SECT_NAME[s + 1]);
    undo_hint(upcase(h));                        /* "CLEAR GROOVE A" */
    slot_own(s);
    for (int tries = 0; tries < 8; tries++) {
        uint16_t d = arr_pattern_copy(s, &scratch);
        scratch.nev = 0;
        for (int k = 0; k < ARR_TRACKS; k++)
            scratch.trk[k].first = scratch.trk[k].count = 0;
        if (arr_store_pattern(s, &scratch, d)) {
            edited(s);
            app.edit_pend &= (uint8_t)~(1u << s);
            app.edited[s] = 1;
            say("CLEARED", SECT_NAME[s + 1]);
            return;
        }
    }
    say_no("NOT CLEARED", "RECORDING");
}
static void act_clear_pattern(void)
{
    char q[24];
    int s = ui.tgt.slot % ARR_NSECT;
    arr_pattern_copy(s, &scratch);
    if (!scratch.nev) {
        say_no(SECT_NAME[s + 1], "HAS NO NOTES");
        return;
    }
    cat_s(cat_s(cat_s(q, "CLEAR "), SECT_NAME[s + 1]), "?");
    upcase(q);
    ask(q, do_clear_pattern);
}
/* BACK TO STYLE: the section plays the song's style again (its user pattern kept, saved first) */
static void act_back_to_style(void)
{
    int s = ui.tgt.slot % ARR_NSECT, st = songs.song[proj.song].style[s], i = style_index(songs.song[proj.song].sty);
    edits_flush();
    if (st >= ARR_USER_PATTERNS)
        say(SECT_NAME[s + 1], "plays the style");
    else if (i >= 0) {
        undo_hint("BACK TO STYLE");
        slot_style(s, style_number(i, s));       /* (saved first; refused while playing with changes unsaved) */
        if (songs.song[proj.song].style[s] != st) {
            char b[24];
            style_name(songs.song[proj.song].style[s], b);
            say("BACK TO", b);
        }
    }
}
/* QUANTISE LD1 ROW 3: the lead's notes in the row (the playing one, else SONG's cursor's) to the GRID (SEQ's); one undo
 * step */
static const uint16_t GRID_TICKS[ARR_NQ] = {ARR_PPQ / 2, ARR_PPQ / 3, ARR_PPQ / 4, ARR_PPQ / 6, ARR_PPQ / 8, 1};
static void act_quant_lead(void)
{
    const song_t *g = csong();
    int k = (app.lead ? app.lead - 1 : 0) % ARR_LEADS, r = lead_row(), n, before = leads.n, from;
    uint32_t end = 0;
    char a[24], *e;
    e = cat_s(cat_s(a, TRACK_NAME[ARR_LD1 + k]), " SECTION ");
    itoa_u((uint32_t)r + 1u, e);
    if (proj.quant % ARR_NQ == ARR_Q_OFF) {
        say("GRID IS OFF", "set it on SEQ");
        return;
    }
    if (r >= g->nrows || !leads_count(&leads, r, k)) {
        say_no(a, "HAS NO NOTES");
        return;
    }
    {   /* the row's length: its loop's beats (an empty loop: a bar of 4), REPEAT times */
        const row_t *w = &g->row[r];
        int b = loop_len(&sloops.loop[w->loop % ARR_LOOPS]);
        end = (uint32_t)(b > 0 ? b : 4) * (w->rep ? w->rep : 1u) * ARR_PPQ;
    }
    undo_commit();                               /* (what came before: a step of its own) */
    from = leads.row0[r];
    lead_write(1);
    n = leads_quantise(&leads, r, k, GRID_TICKS[proj.quant % ARR_NQ], end);
    lead_write(0);
    if (!n) {
        say(a, "ALREADY ON GRID");
        return;
    }
    lead_changed(from, before);
    e = cat_s(a + slen(a), " TO ");
    cat_s(e, GRID_NAME[proj.quant % ARR_NQ]);
    undo_hint("QUANTISE");
    undo_commit();                               /* one step */
    say("QUANTISED", a);
}

/* COPY LD1 TO ROW 3 (the row playing, else SONG's cursor's) from another row (the list's pick): that row's LD1 notes,
 * as played (their roots kept: they move with row 3's chords), in place of row 3's (asked first when it has some);
 * notes past row 3's end left out. One undo step */
static void do_copy_lead(void)
{
    const song_t *g = csong();
    int k = ui.tgt.ltrk % ARR_LEADS, from = ui.tgt.lfrom, to = ui.tgt.lrow, n, j, before = leads.n, put = 0;
    uint32_t end;
    char a[16], b[24];
    if (from >= g->nrows || to >= g->nrows || from == to)
        return;
    {   /* the target row's length: its loop's beats (an empty loop: a bar of 4), REPEAT times */
        const row_t *w = &g->row[to];
        int bt = loop_len(&sloops.loop[w->loop % ARR_LOOPS]);
        end = (uint32_t)(bt > 0 ? bt : 4) * (w->rep ? w->rep : 1u) * ARR_PPQ;
    }
    undo_commit();                               /* (what came before: a step of its own) */
    cat_s(cat_s(a, "COPY "), TRACK_NAME[ARR_LD1 + k]);
    undo_hint(a);
    lead_write(1);
    j = leads_erase(&leads, to, k);
    lead_write(0);
    if (j)
        lead_changed(0, before);
    n = leads_count(&leads, from, k);
    for (j = 0; j < n; j++) {                    /* the j-th note of the row (found again: inserts move the list) */
        lead_ev_t e;
        int c = 0, found = 0;
        for (uint32_t i = leads.row0[from]; i < leads.row0[from + 1] && i < leads.n; i++) {
            const lead_ev_t *x = lead_at_c(&leads, i);
            if (lead_trk(x) == k && c++ == j) {
                e = *x;
                found = 1;
                break;
            }
        }
        if (!found)
            break;
        if (lead_pos(&e) >= end)
            continue;                            /* (past the row's end: it would not play) */
        e.row = (uint8_t)to;
        if (lead_put(&e) < 0)
            break;
        put++;
    }
    undo_commit();                               /* one step */
    itoa_u((uint32_t)to + 1u, cat_s(itoa_u((uint32_t)from + 1u, cat_s(cat_s(b, TRACK_NAME[ARR_LD1 + k]), " SECTION ")), " > "));
    if (put || !n)
        say("COPIED", b);                           /* (else what lead_put said: MEMORY FULL, MELODY FULL) */
}
static void act_copy_lead(void)
{
    const song_t *g = csong();
    char q[32], *e;
    ui.tgt.ltrk = (uint8_t)((app.lead ? app.lead - 1 : 0) % ARR_LEADS);
    ui.tgt.lrow = (uint8_t)lead_row();
    ui.tgt.lfrom = ui.pick_lrow;
    if (ui.tgt.lfrom >= g->nrows || ui.tgt.lfrom == ui.tgt.lrow)
        return;
    if (!leads_count(&leads, ui.tgt.lfrom, ui.tgt.ltrk)) {
        e = cat_s(cat_s(q, TRACK_NAME[ARR_LD1 + ui.tgt.ltrk]), " SECTION ");
        itoa_u(ui.tgt.lfrom + 1u, e);
        say_no(q, "HAS NO NOTES");
        return;
    }
    if (!leads_count(&leads, ui.tgt.lrow, ui.tgt.ltrk)) {
        do_copy_lead();
        return;
    }
    e = cat_s(cat_s(cat_s(q, "REPLACE "), TRACK_NAME[ARR_LD1 + ui.tgt.ltrk]), " IN SECTION ");
    cat_s(itoa_u(ui.tgt.lrow + 1u, e), "?");
    ask(q, do_copy_lead);
}

/* ---- SLOTS: what fills the 16 shared slots, and FREE one */
typedef struct {
    uint8_t kind;                                /* SLOT_NONE (free), SLOT_PATTERN, SLOT_LEAD, SLOT_LOOPS */
    uint8_t song, part;                          /* a lead part's song and part, a song's loops' song */
    uint8_t plays;                               /* a pattern: the songs playing it (bit n) */
    int8_t sect;                                 /* ... the section of the song selected playing it, -1 none */
} slot_who_t;
/* slot i: the song's own (in RAM: its lead parts' and loops' slots, taken or saved), the songs' patterns, else as stored
 * (a pattern no song plays, with notes; a lead part or loops with notes); else free */
static void slot_who(int i, slot_who_t *w)
{
    slot_info_t si;
    memset(w, 0, sizeof *w);
    w->sect = -1;
    for (int k = 0; k < LEAD_PARTS; k++)
        if (app.lslot[k] == i) {
            w->kind = SLOT_LEAD;
            w->song = (uint8_t)proj.song;
            w->part = (uint8_t)k;
            return;
        }
    if (app.lpslot == i) {
        w->kind = SLOT_LOOPS;
        w->song = (uint8_t)proj.song;
        return;
    }
    for (int n = 0; n < ARR_SONGS; n++)
        for (int k = 0; k < ARR_NSECT; k++)
            if (songs.song[n].style[k] == i) {
                w->plays |= (uint8_t)(1u << n);
                if (n == proj.song && w->sect < 0)
                    w->sect = (int8_t)k;
            }
    if (w->plays) {
        w->kind = SLOT_PATTERN;
        return;
    }
    project_slot_info(i, &si, &scratch);
    if ((si.kind == SLOT_LEAD || si.kind == SLOT_LOOPS || si.kind == SLOT_PATTERN) && si.n) {
        w->kind = si.kind;
        w->song = si.song;
        w->part = si.part;
    }
}
static char *song_list(uint8_t plays, char *t)   /* "S1 S3" */
{
    int first = 1;
    *t = 0;
    for (int n = 0; n < ARR_SONGS; n++)
        if (plays >> n & 1u) {
            if (!first)
                *t++ = ' ';
            first = 0;
            *t++ = 'S';
            *t++ = (char)('1' + n);
            *t = 0;
        }
    return t;
}
static int songs_n(uint8_t plays)
{
    int k = 0;
    for (int n = 0; n < ARR_SONGS; n++)
        k += plays >> n & 1u;
    return k;
}
/* what memory place i holds, in the screen's words, each the same way: the song(s) first, then what, then its name:
 * "S1: Groove A (edited)|Funk" (a user pattern: the songs playing it, the section it plays as, its name if it has one),
 * "No song: groove (edited)|Funk", "S2: melodies" (a song's lead notes; "S2: melodies, part 2" its second place),
 * "S1: progressions" (a song's, only when they did not fit the songs' own room), "free". Returns its place in the
 * list (slots_scan): song n's 16 n + its section (grooves), + 8 + part (melodies), + 12 (progressions); grooves no song
 * plays 64; free 80 */
static int slot_text(int i, char *t)
{
    slot_who_t w;
    char *e;
    slot_who(i, &w);
    slot_kind[i] = w.kind;
    *t = 0;
    if (w.kind == SLOT_LEAD || w.kind == SLOT_LOOPS) {
        e = cat_s(t, "S");
        *e++ = (char)('1' + w.song);
        *e = 0;
        if (w.kind == SLOT_LEAD) {
            cat_s(e, w.part ? ": melodies, part 2" : ": melodies");
            return w.song % ARR_SONGS * 16 + 8 + w.part % LEAD_PARTS;
        }
        cat_s(e, ": progressions");
        return w.song % ARR_SONGS * 16 + 12;
    } else if (w.kind == SLOT_PATTERN) {
        char nm[12];
        int sect = w.sect, first = -1;
        nm[0] = 0;
        if (w.sect >= 0)
            pat_name8(app.hdr[w.sect].name, nm);
        else if (project_pattern_load(i, &scratch) == 0)
            pat_name8(scratch.name, nm);
        for (int n = 0; sect < 0 && n < ARR_SONGS; n++)   /* (another song's: the section it plays it as) */
            for (int k = 0; k < ARR_NSECT && sect < 0; k++)
                if (songs.song[n].style[k] == i)
                    sect = k;
        for (int n = ARR_SONGS - 1; n >= 0; n--)     /* (listed with the first song playing it) */
            if (w.plays >> n & 1u)
                first = n;
        e = w.plays ? song_list(w.plays, t) : cat_s(t, "No song");
        e = cat_s(cat_s(cat_s(e, ": "), sect >= 0 ? SECT_NAME[sect % ARR_NSECT + 1] : "groove"), " (edited)");
        if (nm[0])
            cat_s(cat_s(e, "|"), nm);
        return first >= 0 ? first * 16 + (sect >= 0 ? sect % ARR_NSECT : 6) : 64;
    }
    cat_s(t, "free");
    return 80;
}
/* the 16 read, and listed by song (slot_ord: each place in the order slot_text gives, the same in slot order) */
static void slots_scan(void)
{
    uint8_t at[ARR_USER_PATTERNS];
    int n = 0;
    for (int i = 0; i < ARR_USER_PATTERNS; i++)
        at[i] = (uint8_t)slot_text(i, slot_txt[i]);
    for (int k = 0; k <= 80; k++)
        for (int i = 0; i < ARR_USER_PATTERNS; i++)
            if (at[i] == k)
                slot_ord[n++] = (uint8_t)i;
}
/* MEMORY from a list (HOME: back to it), or from the hint after a MEMORY FULL (HOME: the page) */
static void slots_open(int from_list)
{
    lst.back_sel = from_list ? lst.sel : 255u;
    lst.back_top = lst.top;
    lst.open = 1;
    lst.slots = 1;
    lst.sel = lst.top = 0;
    slots_scan();
}
static void slots_back(void)
{
    lst.slots = 0;
    if (lst.back_sel == 255u) {
        lst.open = 0;
        return;
    }
    lst.sel = lst.back_sel;
    lst.top = lst.back_top;
}
/* a slot freed: what NO FREE SLOT left playing but not kept takes it now (a section of a style changed: its own user
 * pattern; the song's loops changed: their slot), said in a, b */
static void slots_retry(char *a, char *b)
{
    const song_t *g = csong();
    for (int s = 0; s < ARR_NSECT; s++)
        if (g->style[s] >= ARR_USER_PATTERNS &&
            (app.edited[s] || (app.edit_pend >> s & 1u) || arr_dirty[s] != app.saved[s]) && slot_own(s) == 0 &&
            g->style[s] < ARR_USER_PATTERNS) {
            cat_s(cat_s(a, SECT_NAME[s + 1]), " KEPT");   /* "GROOVE A KEPT IN MEMORY 14" */
            pat_name(g->style[s], cat_s(b, "IN "));
            app.songs_dirty = 1;
            return;
        }
    if (app.lpslot < 0 && !loops_is_default(sloops.loop) && loops_slot_take() == 0 && app.lpslot >= 0) {
        app.lpdirty = 1;
        app.lpsum = ~loops_sum();                /* (MEMORY FULL took them as said: they differ, saved now) */
        cat_s(a, "PROGS KEPT");
        pat_name(app.lpslot, cat_s(b, "IN "));
    }
}
/* FREE: slot ui.tgt.free let go. A pattern the songs play: those sections back to their song's style, the pattern
 * erased (not undone: its notes are gone); a lead part: its notes erased; a song's loops: back to the factory's (the
 * song selected's: an undo step; another song's: let go in the flash). Saved at once (the slot free for what needs it) */
static void do_free_slot(void)
{
    int i = ui.tgt.free % ARR_USER_PATTERNS;
    slot_who_t w;
    char a[16], b[32];                               /* ("S1 S2 S3 S4 BACK TO STYLE": 26) */
    if (arr_playing) {                           /* (PLAY during the question) a flash write pauses the audio */
        say_no("FREE", "STOP FIRST");
        return;
    }
    slot_who(i, &w);
    pat_name(i, a);                              /* "MEMORY 2 FREE NOW", "MEMORY 2 S1 BACK TO STYLE" */
    cat_s(b, "FREE NOW");
    if (w.kind == SLOT_PATTERN) {
        edits_flush();
        undo_commit();
        for (int n = 0; n < ARR_SONGS; n++) {
            song_t *g = &songs.song[n];
            for (int k = 0; k < ARR_NSECT; k++) {
                int to;
                if (g->style[k] != i)
                    continue;
                to = song_style_base(g->sty) == (int)g->sty ? g->sty + k : ARR_FACTORY0 + k;
                g->style[k] = (uint16_t)to;
                app.songs_dirty = 1;
                if (n == proj.song)
                    slot_load(k, to);
            }
        }
        pattern_empty(&scratch);
        project_pattern_save(i, &scratch);
        save_all_now();
        undo_sync();
        if (w.plays)
            cat_s(song_list(w.plays, b), " BACK TO STYLE");
        app.chg++;
        app.gen++;
    } else if (w.kind == SLOT_LEAD && w.song == proj.song) {
        int k = w.part % LEAD_PARTS;
        undo_hint(k ? "FREE MELODY 2" : "FREE MELODY 1");
        lead_write(1);
        leads_erase_at(&leads, (uint32_t)k * LEAD_PART_NOTES, leads.part[k].n);
        lead_write(0);
        if (k == 0 && leads.part[0].n) {         /* part 1's notes are part 0's now: its slot holds them, this one goes */
            app.lslot[0] = app.lslot[1];
            app.lslot[1] = (int8_t)i;
        }
        app.ldirty = (1u << LEAD_PARTS) - 1u;
        save_all();
        cat_s(b, "MELODY NOTES CLEARED");
    } else if (w.kind == SLOT_LOOPS && w.song == proj.song && app.lpslot == i) {
        undo_hint("PROGS FACTORY");
        songs_write(1);
        loops_default(sloops.loop);
        songs_write(0);
        save_all();
        cat_s(b, "FACTORY PROGS");
    } else if (w.kind == SLOT_LEAD || w.kind == SLOT_LOOPS) {
        if (project_slot_clear(i) != 0) {
            say_no("NOT FREED", "FLASH ERROR");
            return;
        }
        if (w.kind == SLOT_LOOPS && w.song != proj.song && songs.plen[w.song % ARR_SONGS] == ARR_PLEN_SLOT) {
            songs.plen[w.song % ARR_SONGS] = 0;      /* another song's: the factory's again (the slot first: a power
                                                      * cut between leaves the songs saying a slot that is gone: the
                                                      * same) */
            app.songs_dirty = 1;
            save_all();
        }
    } else
        return;
    slots_retry(a, b);                           /* a change MEMORY FULL left unkept: kept now */
    lst.open = 1;                                /* (the question closed the list: SLOTS again, as it is now) */
    lst.slots = 1;
    slots_scan();
    say(a, b);
}
static void act_free_slot(int i)
{
    slot_who_t w;
    char q[48], *e;
    if (slot_kind[i % ARR_USER_PATTERNS] == SLOT_NONE)
        return;
    if (arr_playing) {
        say_no("FREE", "STOP FIRST");
        return;
    }
    ui.tgt.free = (uint8_t)i;
    slot_who(i, &w);
    if (w.kind == SLOT_PATTERN) {
        e = cat_s(pat_name(i, cat_s(q, "FREE ")), "? ");   /* "FREE MEMORY 3? S1 BACK TO STYLE" */
        if (songs_n(w.plays) > 1)
            cat_s(itoa_u((uint32_t)songs_n(w.plays), e), " SONGS BACK TO STYLE");
        else if (w.plays)
            cat_s(song_list(w.plays, e), " BACK TO STYLE");
        else
            cat_s(e, "NOTES CLEARED");
    } else if (w.kind == SLOT_LEAD) {
        e = cat_s(q, "CLEAR S");
        *e++ = (char)('1' + w.song);
        *e = 0;
        cat_s(e, w.part ? " MELODIES, PART 2?" : " MELODIES?");
    } else if (w.kind == SLOT_LOOPS) {
        e = cat_s(q, "S");
        *e++ = (char)('1' + w.song);
        cat_s(e, "'S PROGRESSIONS BACK TO FACTORY?");
    } else {
        slots_scan();                            /* (free meanwhile) */
        return;
    }
    ask(q, do_free_slot);
}
/* FACTORY RESET (Setup's list): asks; stopped only (a flash write pauses the audio); then Polly as on a new FM-1, as
 * after a restore (app_restored: all of it from the flash again); not undone */
static void do_factory_reset(void)
{
    if (arr_playing) {
        say_no("RESET", "STOP FIRST");
        return;
    }
    app.edit_pend = 0;                           /* (nothing kept: its changes go with the rest) */
    if (project_factory_reset(&songs, &scratch) != 0) {
        say_no("NOT RESET", "FLASH ERROR");
        app_restored();
        return;
    }
    app_restored();
    say("FACTORY RESET", "AS NEW");
}
static void act_factory_reset(void)
{
    if (arr_playing) {
        say_no("RESET", "STOP FIRST");
        return;
    }
    ask("ERASE ALL SONGS AND MEMORY?", do_factory_reset);
}
/* ---- Bluetooth (bt.c): audio on or off, MIDI on or off, the device list's rows; every frame what changed */
static void bt_keep(void)                        /* the settings into the project (saved as any change) */
{
    proj.bt = bt_bits();
    mark_dirty();
}
static void bt_audio_set(int on)                 /* BT AUDIO: on connects the last device; off ends the link */
{
    bt.want = (uint8_t)(on != 0);
    bt_keep();
    BTA(on)(on);
    if (on && BTA(known)(0, 0) && !bt_linking(BTA(state)()) && BTA(state)() != PLAT_BTA_STREAMING) {
        bt.cur = 0;
        BTA(reconnect)(0);
    }
}
static void bt_midi_set(int on)                  /* BT MIDI: off ends its link and stops advertising once the radio is
                                                  * up (bt_poll; the audio goes on: the radio stays up for it) */
{
    bt.midi = (uint8_t)(on != 0);
    bt_keep();
    if (on)
        plat_ble_enable(1);
}
static void bt_open(void)                        /* AUDIO DEVICE, SEL: its list (HOME: back to Setup's) */
{
    lst.back_sel = lst.sel;
    lst.back_top = lst.top;
    lst.bt = 1;
    lst.sel = lst.top = 0;
    ui.pick_bt = 0;
}
static void bt_back(void)
{
    lst.bt = 0;
    lst.sel = lst.back_sel;
    lst.top = lst.back_top;
}
static void do_bt_forget(void)
{
    int i = ui.pick_bt;
    char nm[17];
    if (!BTA(known)(i, nm))
        return;
    if (i == bt.cur && BTA(state)() != PLAT_BTA_OFF)
        BTA(hangup)();                           /* (the device forgotten plays no more) */
    BTA(forget)(i);
    bt.cur = (uint8_t)(i < bt.cur ? bt.cur - 1 : i == bt.cur ? 0 : bt.cur);
    ui.pick_bt = 0;
    lst.open = 1;                                /* (back in the device list: the question's yes closed it) */
    say("FORGOTTEN", nm);
}
static void bt_row(void)                         /* a device's row, SEL: connect it (BT AUDIO on) */
{
    const char *nm = lst.row[lst.sel].name;
    int j = (int)((nm - bt_nm[0]) / (int)sizeof bt_nm[0]);
    if (j < 0 || j >= BT_ROWS)
        return;
    bt.want = 1;
    bt_keep();
    BTA(on)(1);
    if (bt_ix[j] & 0x80) {
        bt.cur = (uint8_t)(bt_ix[j] & 0x7F);
        BTA(reconnect)(bt.cur);
    } else {
        bt.cur = 0;                              /* (a new one becomes the last one) */
        BTA(pick)(bt_ix[j]);
    }
    say("CONNECTING", bt_nm[j]);
}
static void bt_poll(void)
{
    int st, up = lst.open && lst.bt;
    if (!lst.open)
        lst.bt = 0;
    if (bt.boot && plat_ble_state() == BLE_READY) {   /* power-on: the last device again, if audio was on */
        bt.boot = 0;
        if (bt.want) {
            BTA(on)(1);
            if (BTA(known)(0, 0)) {
                bt.cur = 0;
                BTA(reconnect)(0);
            }
        }
    }
    if (!bt.midi && plat_ble_state() == BLE_READY)   /* Bluetooth MIDI off: once the radio is up (fm1-base starts it
                                                      * advertising; it reads off after, so this is done once) */
        plat_ble_enable(0);
    if (up && !bt.list) {                        /* the device list opened: look (not while a device is linked) */
        BTA(on)(1);
        st = BTA(state)();
        if (!bt_linking(st) && st != PLAT_BTA_STREAMING)
            BTA(scan)(1);
    } else if (!up && bt.list) {                 /* and closed: stop looking; audio off again if it was off */
        if (BTA(state)() == PLAT_BTA_SCANNING)
            BTA(scan)(0);
        if (!bt.want)
            BTA(on)(0);
    }
    bt.list = (uint8_t)up;
    st = BTA(state)();
    if (st != bt.was) {
        char nm[17];
        if (!BTA(known)(bt.cur, nm))
            nm[0] = 0;
        if (st == PLAT_BTA_STREAMING)
            say("BT AUDIO", nm);
        else if (st == PLAT_BTA_REFUSED)
            say_no("BT AUDIO", "REFUSED");
        else if (st == PLAT_BTA_FAILED && (bt_linking(bt.was) || bt.was == PLAT_BTA_STREAMING))
            say_no("BT AUDIO", bt.was == PLAT_BTA_STREAMING ? "LOST" : "NO ANSWER");
        bt.was = (uint8_t)st;
    }
}
/* the settings: read from the project at power-on; afterwards the FM-1's as they are, whichever project was loaded
 * since (a restore, a test session, FACTORY RESET keep them) */
static void bt_ui_init(void)
{
    if (!bt.read) {
        bt.read = 1;
        bt.want = (uint8_t)((proj.bt & BT_AUDIO_ON) != 0);
        bt.midi = (uint8_t)((proj.bt & BT_MIDI_OFF) == 0);
        bt.boot = (uint8_t)(bt.want != 0);
#if !FM1B_BT_AUDIO
        sb.on = 0;                               /* (the stand-in's radio starts off, as the FM-1's at power-on) */
        sb.st = PLAT_BTA_OFF;
#endif
    } else if (proj.bt != bt_bits()) {
        proj.bt = bt_bits();
        if (!ts.on)
            mark_dirty();
    }
}
static void action_run(int a)
{
    ui.tgt.loop = app.loop;                      /* what it acts on: now (a question's yes: still this) */
    ui.tgt.prog = ui.pick_prog;
    ui.tgt.song = ui.pick_song;
    ui.tgt.trk = proj.trk;                       /* (a pattern's track: a lead's actions take their own) */
    ui.tgt.slot = (uint8_t)eslot();
    switch (a) {
    case A_LOAD_PROG: act_load_progression(); break;
    case A_STYLE_TEMPO: act_style_tempo(); break;
    case A_FACTORY_RESET: act_factory_reset(); break;
    case A_CLEAR_LOOP: act_clear_loop(); break;
    case A_CLEAR_CHORD: act_clear_chord(); break;
    case A_STEP: break;
    case A_USB_AUDIO: case A_PC_AUDIO: case A_EASY: break;
    case A_BT_AUDIO:                             /* (ALGORITHM or SEL: on or off) */
        bt_audio_set(!bt.want);
        say("BT AUDIO", bt.want ? "ON" : "OFF");
        return;
    case A_BT_MIDI:
        bt_midi_set(!bt.midi);
        say("BT MIDI", bt.midi ? "ON" : "OFF");
        return;
    case A_BT_ADEV:
        bt_open();
        return;                                  /* (the list stays: the devices in it) */
    case A_BT_DEV:
        bt_row();
        return;                                  /* (the list stays: the row says how it goes) */
    case A_BT_LOOK:
        if (bt_linking(BTA(state)()) || BTA(state)() == PLAT_BTA_STREAMING)
            BTA(hangup)();                       /* (looking ends the link: the radio does one or the other) */
        BTA(on)(1);
        BTA(scan)(1);
        say("LOOKING", "PAIRING MODE ON?");
        return;
    case A_BT_FORGET: {
        char q[32], nm[17];
        if (!BTA(known)(ui.pick_bt, nm))
            return;
        cat_s(cat_s(cat_s(q, "FORGET "), nm), "?");
        upcase(q);
        ask(q, do_bt_forget);
        return;
    }
    case A_PLAY_FROM: song_play_from(app.row); break;
    case A_INSERT_ROW: act_row(1); break;
    case A_DELETE_ROW: act_row(0); break;
    case A_CLEAR_SONG: act_clear_song(); break;
    case A_NEW_SONG: act_new_song(); break;
    case A_COPY_SONG: act_copy_song(); break;
    case A_ERASE_TRACK: act_erase_track(); break;
    case A_CLEAR_PATTERN: act_clear_pattern(); break;
    case A_BACK_TO_STYLE: act_back_to_style(); break;
    case A_ERASE_LEAD_ROW: act_erase_lead(1); break;
    case A_ERASE_LEAD: act_erase_lead(0); break;
    case A_QUANT_LEAD_ROW: act_quant_lead(); break;
    case A_COPY_LEAD: act_copy_lead(); break;
    case A_MATCH_BARS: bars_to_loop(); break;
    case A_SLOTS:
        slots_open(1);
        return;                                  /* (the list stays: SLOTS in it) */
    default: break;
    }
    if (!ui.ask)                                 /* done (or said why not): back to the page */
        lst.open = 0;
}

/* SAVE + white key n (principle 5): HOME, LOOP: the loop playing into Ln; SEQ: the pattern into P(n). Asks first
 * when the target holds chords / notes */
static void do_copy_loop(void)
{
    char a[8], b[20];
    undo_hint("COPY PROG");
    songs_write(1);
    sloops.loop[ui.copy_to % ARR_LOOPS] = sloops.loop[ui.copy_src % ARR_LOOPS];
    songs_write(0);
    loop_name_l(ui.copy_src, a);
    loop_name_l(ui.copy_to, cat_s(b, "COPIED TO "));
    say(a, b);
}
static void do_copy_pattern(void)
{
    int s = ui.tgt.slot % ARR_NSECT, st = songs.song[proj.song].style[s], to = ui.copy_to % ARR_USER_PATTERNS;
    uint16_t d;
    char a[24], t[24];
    if (arr_playing) {                           /* (PLAY during the question) a flash write pauses the audio */
        say_no("COPY", "STOP FIRST");
        return;
    }
    pat_name(to, cat_s(t, "COPIED TO "));        /* "POP (YOURS) COPIED TO MEMORY 7" */
    edits_flush();
    undo_commit();                               /* (a copy into the flash: not undone; the slots given it followed) */
    for (int j = 0; j < ARR_NSECT; j++)          /* another section plays it, changed: those changes first */
        if (j != s && songs.song[proj.song].style[j] == to && slot_unsaved(j)) {
            char u[24];
            pat_name(to, a);                     /* "MEMORY 7 UNSAVED IN GROOVE B" */
            cat_s(cat_s(u, "UNSAVED IN "), SECT_NAME[j + 1]);
            say(a, u);
            return;
        }
    d = arr_pattern_copy(s, &scratch);
    if (project_pattern_save(to, &scratch) != 0) {
        say_no("NOT COPIED", "FLASH ERROR");
        return;
    }
    if (to == st) {                              /* into its own: saved */
        app.saved[s] = d;
        app.edited[s] = 0;
    }
    for (int j = 0; j < ARR_NSECT; j++)          /* the other slots playing that pattern get the copy */
        if (j != s && songs.song[proj.song].style[j] == to) {
            arr_load_pattern(j, &scratch);
            slot_cache(j, &scratch);
            app.saved[j] = arr_dirty[j];
        }
    undo_sync();
    pat_title(s, a);
    say(upcase(a), t);
}
static void copy_to(int n)
{
    char q[32];
    ui.copy_to = (uint8_t)n;
    ui.tgt.slot = (uint8_t)eslot();
    if (list_loops()) {
        /* the loop playing: in SONG the row's; else app.loop, the loop the LOOP screen shows (in FREE too: the
         * one last picked) */
        int src = app.mode == ARR_SONG && arr_loop_now >= 0 && arr_loop_now < ARR_LOOPS ? arr_loop_now : app.loop;
        ui.copy_src = (uint8_t)src;
        if (n == src) {
            say("COPY", "SAME PROGRESSION");
        } else if (sloops.loop[n].bars)
            ask_loop("REPLACE ", n, do_copy_loop);
        else
            do_copy_loop();
    } else if (ui.page == P_PATTERN || ui.page == P_PATSET) {
        if (arr_playing) {                       /* a flash write pauses the audio */
            say_no("COPY", "STOP FIRST");
            return;
        }
        if (slot_held(n)) {                      /* a slot holding lead notes or a song's loops: never a pattern's */
            slot_info_t si;
            pat_name(n, q);
            project_slot_info(n, &si, &scratch);
            say(q, si.kind == SLOT_LOOPS || n == app.lpslot ? "HOLDS PROGRESSIONS" : "HOLDS MELODY NOTES");
            return;
        }
        if (n != songs.song[proj.song].style[ui.tgt.slot] && !pattern_blank(n)) {
            cat_s(pat_name(n, cat_s(q, "REPLACE ")), "?");   /* "REPLACE MEMORY 7?" */
            ask(q, do_copy_pattern);
        } else
            do_copy_pattern();
    } else
        say_no("COPY", "ON HOME, ARP, SEQ");
}

/* the record grid (Pattern page KNOB 1): clockwise finer, 1/8 .. 1/32, then off */
static void grid_turn(int32_t e)
{
    int q = proj.quant + (e > 0 ? 1 : -1);
    if (q >= 0 && q < ARR_NQ) {
        proj.quant = (uint8_t)q;
        arr_set_quant(q);
        mark_dirty();
    }
}
/* HOME's KNOB 4, LOOP: "-" (FREE: the band follows your chords) or L1..L16 (that loop goes round; while playing from
 * the next bar line, as HOME + a white key). In SONG it shows "Song": a turn leaves the song, from the loop it plays
 * (stopped: the cursor's row's) */
static void loop_knob(int32_t e)
{
    const song_t *g = csong();
    int cur = app.mode == ARR_LOOP ? app.loop + 1 : 0, to;
    if (app.mode == ARR_SONG)
        cur = 1 + (arr_playing && arr_loop_now >= 0 && arr_loop_now < ARR_LOOPS ? arr_loop_now
                   : g->nrows ? g->row[app.row < g->nrows ? app.row : 0].loop % ARR_LOOPS : app.loop);
    to = clampi(cur + accel(EN_K4, e), 0, ARR_LOOPS);
    if (to == cur && app.mode != ARR_SONG)
        return;
    if (!to) {
        mode_set(ARR_FREE);
        return;
    }
    app_loop_set(to - 1);
    mode_set(ARR_LOOP);
}
/* HOME's knobs: the song's style, tempo, TRANSPOSE; LOOP */
static void home_knob(int k, int32_t e)
{
    song_t *g = csong();
    switch (k) {
    case 0: style_turn(accel(EN_K1, e)); break;
    case 1: set_tempo_hand(g->tempo + accel(EN_K2, e)); break;
    case 2: set_transpose(g->transpose + e); break;   /* (no acceleration: 12 steps) */
    case 3: loop_knob(e); break;
    default: break;
    }
}
/* an 8-bit setting of the selected track (of the pattern playing) moved, kept in lo..hi */
static void trk_set(uint8_t *v, int to, int lo, int hi)
{
    to = clampi(to, lo, hi);
    if (*v == (uint8_t)to)
        return;
    *v = (uint8_t)to;
    edited(eslot());
}
/* BARS longer: the new bars repeat the pattern's, each track by its own (the fewest bars its notes repeat in over the
 * old bars: a 1-bar groove repeats bar 1, a 2-bar line bars 1-2, bar 3 of 1 2 1 is bar 1 again), so the drums and the
 * comping go on. A track with notes there already (kept past a shortened length) keeps them. Into p (its bars `to`,
 * its notes as they were at `from` bars); the notes added, -1 when they don't fit (ARR_NEV: none added) */
static int bar_same(const pattern_t *p, const arr_trk_t *t, uint32_t a, uint32_t b, uint32_t blen)
{
    uint32_t e = (uint32_t)t->first + t->count, na = 0, nb = 0;
    if (e > p->nev)
        e = p->nev;
    for (uint32_t i = t->first; i < e; i++) {
        const arr_ev_t *x = &p->ev[i];
        uint32_t m;
        if (x->tick / blen == b)
            nb++;
        if (x->tick / blen != a)
            continue;
        na++;
        for (m = t->first; m < e; m++) {         /* its twin in bar b */
            const arr_ev_t *y = &p->ev[m];
            if (y->tick / blen == b && y->tick % blen == x->tick % blen && y->note == x->note && y->vel == x->vel)
                break;                           /* (lengths aside: a copy at the end was cut to it) */
        }
        if (m == e)
            return 0;
    }
    return na == nb;
}
static int pattern_repeat(pattern_t *p, int from, int to)
{
    uint32_t blen = (uint32_t)(p->beats ? p->beats : 4) * ARR_PPQ, lo = (uint32_t)from * blen, hi = (uint32_t)to * blen;
    int per[ARR_TRACKS], add = 0;
    if (from < 1 || to <= from)
        return 0;
    for (int t = 0; t < ARR_TRACKS; t++) {
        const arr_trk_t *k = &p->trk[t];
        uint32_t e = (uint32_t)k->first + k->count, src = 0, there = 0;
        per[t] = 0;
        if (e > p->nev)
            e = p->nev;
        for (uint32_t i = k->first; i < e; i++) {
            src += p->ev[i].tick < lo;
            there += p->ev[i].tick >= lo && p->ev[i].tick < hi;
        }
        if (!src || there)
            continue;                            /* nothing to repeat, or its notes there come back */
        for (per[t] = 1; per[t] < from; per[t]++) {
            int j;
            for (j = per[t]; j < from && bar_same(p, k, (uint32_t)j, (uint32_t)(j - per[t]), blen); j++)
                ;
            if (j == from)
                break;
        }
        for (int b = from; b < to; b++)
            for (uint32_t i = k->first; i < e; i++)
                add += p->ev[i].tick / blen == (uint32_t)(b % per[t]);
    }
    if (p->nev + add > ARR_NEV)
        return -1;
    for (int t = 0; t < ARR_TRACKS; t++)
        for (int b = from; b < to && per[t]; b++) {
            uint32_t sb = (uint32_t)(b % per[t]);
            for (uint32_t c = 0; c < p->trk[t].count; c++) {   /* (the source bar's notes: before the new ones) */
                const arr_ev_t *x = &p->ev[p->trk[t].first + c];
                uint32_t tick = (uint32_t)b * blen + x->tick % blen, len = x->len;
                if (x->tick >= lo || x->tick / blen != sb)
                    continue;
                if (len > hi - tick)
                    len = hi - tick;
                np_insert(p, t, tick, len, x->note, x->vel);
            }
        }
    return add;
}
/* BARS (Pattern setup's KNOB 1, SEL's BARS AS THE LOOP): the section's pattern `to` bars long, stored at once (longer:
 * its bars repeated into the new ones, pattern_repeat; the engine keeps it in step with the loop, arr.h) */
static void bars_set(int s, int to)
{
    to = clampi(to, 1, ARR_MAXBARS);
    if (to == app.hdr[s].bars)
        return;
    app.hdr[s].bars = (uint8_t)to;
    edited(s);                                   /* (a style's section: a user pattern first) */
    for (int tries = 0; tries < 8; tries++) {
        uint16_t d = arr_pattern_copy(s, &scratch);
        int from = scratch.bars, r = 0;
        edit_apply(s, &scratch);
        if (scratch.bars > from && (r = pattern_repeat(&scratch, from, scratch.bars)) < 0) {
            char a[12];
            itoa_u((uint32_t)to, cat_s(a, "BARS "));
            say(a, "FULL: NOT REPEATED");
        }
        if (arr_store_pattern(s, &scratch, d)) {
            app.edit_pend &= (uint8_t)~(1u << s);
            app.edited[s] = 1;
            app.gen++;
            break;
        }
    }
}
/* the pattern as long as the loop it plays with (REC's screen: SEL; the list's BARS AS THE LOOP) */
static void bars_to_loop(void)
{
    int n = loop_longer();
    char a[12];
    if (!n)
        return;
    bars_set(eslot(), n);
    itoa_u((uint32_t)n, cat_s(a, "BARS "));
    say(a, "AS THE PROGRESSION");
}
#define MUTE_BURST_MS 150u                       /* detents closer than this: one turn */
/* a track muted / unmuted: the song's (every section), live; not an edit of the pattern (a style's section stays
 * the style's). In SONG the section's (as the Song page's black keys: saved with the song): playing, the section
 * playing (heard now); stopped, the Song page's cursor's (mute_row). The Intro or the Ending playing (no section):
 * by hand, until the next section */
static void mute_toggle(int trk)
{
    if (trk >= ARR_TRACKS && app.mode != ARR_SONG) {   /* a lead: in a song only (its rows' mutes) */
        say_no("MELODIES PLAY", "IN A SONG");
        return;
    }
    if (app.mode == ARR_SONG) {
        int t = trk < ARR_ALLTRK ? trk : 0, r = mute_row(), on;
        song_t *g = csong();
        char a[28];
        ui.act_t = plat_ms();
        if (r < 0) {                             /* the Intro, the Ending: the engine's, until the next section */
            arr_track_mute(t, !(arr_mutes >> t & 1u));
            return;
        }
        if (r >= g->nrows) {                     /* stopped on the END row: no section */
            say_no("NO SECTION", "AT THE CURSOR");
            return;
        }
        songs_write(1);
        if (t >= ARR_TRACKS)
            g->row[r].lmute ^= (uint8_t)(1u << (t - ARR_TRACKS));
        else
            g->row[r].mute ^= (uint8_t)(1u << t);
        songs_write(0);
        on = t >= ARR_TRACKS ? g->row[r].lmute >> (t - ARR_TRACKS) & 1u : g->row[r].mute >> t & 1u;
        if (arr_playing && arr_mode == ARR_SONG && arr_loop_now >= 0 && r == arr_row)
            arr_track_mute(t, on);               /* the section playing: heard now (its next start would anyway) */
        itoa_u((uint32_t)r + 1u, cat_s(a, on ? "MUTED IN SECTION " : "PLAYS IN SECTION "));
        say(TRACK_NAME[t], a);
        return;
    }
    csong()->mute ^= (uint8_t)(1u << (trk & 7));
    mutes_apply();
    app.songs_dirty = 1;
    app.chg++;
    app.gen++;
    ui.act_t = plat_ms();
}
/* a lead track's sound or mixer setting moved (the song's: saved with the songs), to the engine's copy */
static void lsnd_set(uint8_t *v, int to, int lo, int hi)
{
    to = clampi(to, lo, hi);
    if (*v == (uint8_t)to)
        return;
    *v = (uint8_t)to;
    lead_sounds_sync();
    song_touched();
}
/* EDIT's and the Mixer's knobs with a lead selected: SOUND, CHANNEL, VELOCITY; VOLUME, PAN, REVERB, CHORUS; BRIGHT,
 * RESO. Its type (as played), range (all) and high key (off) are fixed: no knobs for them */
static void lead_knob(int k, int32_t e)
{
    lead_trk_t *l = sel_lead();
    int d = e > 0 ? 1 : -1;
    switch (ui.page) {
    case P_TRACK:                                /* SOUND, CHANNEL, -, VELOCITY (one page) */
        if (k == 0) {
            uint8_t was = l->program;
            if ((l->chan & 15u) != 9u)
                lsnd_set(&l->program, l->program + accel(EN_K1, e), 0, 127);
            if (l->program != was)
                sound_preview();
        } else if (k == 1)
            lsnd_set(&l->chan, l->chan + d, 0, ARR_CHAN_MAX);   /* (16 is the click's) */
        else if (k == 3)                         /* VELOCITY: the notes recorded from now on */
            lsnd_set(&l->vel, l->vel + accel(EN_K4, e), 1, 127);
        break;
    case P_MIXER: {
        uint8_t *v = k == 0 ? &l->vol : k == 1 ? &l->pan : k == 2 ? &l->rev : &l->cho;
        lsnd_set(v, *v + accel(EN_K1 + k, e), 0, 127);
        break;
    }
    case P_TONE:                                 /* brightness, resonance: stored XOR 64 (0 neutral) */
        if (k < 2) {
            uint8_t *v = k == 0 ? &l->bright : &l->reso;
            int to = clampi((*v ^ 64) + accel(EN_K1 + k, e), 0, 127);
            lsnd_set(v, to ^ 64, 0, 127);
        }
        break;
    default: break;
    }
}
static void edit_knob(int k, int32_t e)
{
    int s = eslot(), d = e > 0 ? 1 : -1;
    arr_trk_t *t = &app.trk[s][proj.trk];
    if (app.lead && (ui.page == P_TRACK || ui.page == P_TRACK2 || ui.page == P_MIXER || ui.page == P_TONE)) {
        lead_knob(k, e);
        return;
    }
    switch (ui.page) {
    case P_PATTERN:
        if (k == 0)
            grid_turn(e);                        /* the record grid */
        else if (k == 1 || k == 2) {             /* BAR, BEAT: the cursor (the beat kept; the bar's last at most) */
            int bpb = pat_beats(s), nb = app.hdr[s].bars ? app.hdr[s].bars : 1, c = pat_cur(s);
            int bar = c / bpb, p = c % bpb;
            if (k == 1)
                bar = clampi(bar + accel(EN_K2, e), 0, nb - 1);
            else
                p = clampi(p + accel(EN_K3, e), 0, bpb - 1);
            ui.pcur = (uint8_t)(bar * bpb + p);
        } else if (k == 3)
        {                                        /* a turn, either way: muted / plays; once a burst */
            uint32_t now = plat_ms();
            if (now - ui.mute_t >= MUTE_BURST_MS)
                mute_toggle(sel_trk());
            ui.mute_t = now;
        }
        break;
    case P_PATSET:
        if (k == 0)
            bars_set(s, app.hdr[s].bars + d);   /* (longer: the bars repeated into the new ones) */
        else if (k == 1) {
            int to = clampi(app.hdr[s].beats + d, 2, 7);
            if (to != app.hdr[s].beats) {
                app.hdr[s].beats = (uint8_t)to;
                edited(s);
            }
        } else if (k == 2)
            ui.name_cur = (uint8_t)clampi(ui.name_cur + d, 0, 7);
        else {
            char *c = &app.hdr[s].name[ui.name_cur];
            int i = 0;
            while (i < NNAME_CHARS && NAME_CHARS[i] != (*c ? *c : ' '))
                i++;
            i = ((i + accel(EN_K4, e)) % NNAME_CHARS + NNAME_CHARS) % NNAME_CHARS;
            *c = NAME_CHARS[i];
            edited(s);
        }
        break;
    case P_TRACK:
        if (k == 0) {
            uint8_t was = t->program;
            if ((t->chan & 15u) != 9u)
                trk_set(&t->program, t->program + accel(EN_K1, e), 0, 127);
            if (t->program != was)
                sound_preview();
        } else if (k == 1)
            trk_set(&t->x.type, t->x.type + d, 0, NXT - 1);
        else if (k == 2)
            trk_set(&t->x.lo, t->x.lo + accel(EN_K3, e), 0, t->x.hi);
        else
            trk_set(&t->x.hi, t->x.hi + accel(EN_K4, e), t->x.lo, 127);
        break;
    case P_TRACK2:
        if (k == 0)
            trk_set(&t->x.hikey, t->x.hikey + d, 0, XT_NOKEY);
        else if (k == 1)
            trk_set(&t->chan, t->chan + d, 0, ARR_CHAN_MAX);
        break;
    case P_MIXER: {
        uint8_t *v = k == 0 ? &t->vol : k == 1 ? &t->pan : k == 2 ? &t->rev : &t->cho;
        trk_set(v, *v + accel(EN_K1 + k, e), 0, 127);
        break;
    }
    case P_TONE:                                 /* brightness, resonance: stored XOR 64 (0 neutral) */
        if (k < 2) {
            uint8_t *v = k == 0 ? &t->bright : &t->reso;
            int to = clampi((*v ^ 64) + accel(EN_K1 + k, e), 0, 127);
            trk_set(v, to ^ 64, 0, 127);
        }
        break;
    case P_MASTER: {
        uint8_t *v = k == 0 ? &proj.rev_type : k == 1 ? &proj.rev_level : k == 2 ? &proj.cho_type : &proj.cho_level;
        int to = k == 1 || k == 3 ? clampi(*v + accel(EN_K1 + k, e), 0, 127) : clampi(*v + d, 0, k == 0 ? 4 : 3);
        if (to != *v) {
            *v = (uint8_t)to;
            fx_apply();
            mark_dirty();
        }
        break;
    }
    default: break;
    }
}
static void knob(int k, int32_t e)
{
    if (ui.page == P_NOTES)
        ne_knob(k, e);
    else if (ui.page == P_HOME)
        home_knob(k, e);
    else if (ui.page >= P_PATTERN && ui.page <= P_MASTER)
        edit_knob(k, e);
    else if (ui.page != P_PANEL)
        song_page_knob(k, e);
    else
        return;
    touch(k);
}
/* PRESETS on the Pattern pages: the pattern the section playing plays (the song's choice); while playing only
 * when its changes are saved (a save would pause the audio) */
static void pattern_pick(int32_t e)
{
    int s = eslot();
    slot_style(s, style_step(s, songs.song[proj.song].style[s], e > 0 ? 1 : -1));
}
static void presets(int32_t e)
{
    int d = e > 0 ? 1 : -1;
    if (ui.btn >> B_HOME & 1u) {                 /* HOME held: the song, on any page */
        ui.btn_used |= 1u << B_HOME;
        song_pick(d);
    } else if (ui.page == P_HOME || ui.page == P_LOOP || ui.page == P_LOOP2) {   /* the next loop (MODE LOOP) */
        /* (the loop the screen shows: LOOP always, HOME in LOOP; the next one is the first detent's. HOME in FREE or
         * SONG shows none: the one last picked first) */
        int shown = app.mode == ARR_LOOP || (app.mode == ARR_FREE && ui.page != P_HOME);
        int n = shown ? clampi(app.loop + d, 0, ARR_LOOPS - 1) : app.loop;
        if (app.mode != ARR_LOOP || n != app.loop)
            loop_pick(n);
    } else if (song_page()) {                    /* the next row (the END row after the last) */
        app.row = (uint8_t)clampi(app.row + d, 0, csong()->nrows);
        ui.row_follow = 0;
        touch(0);
    } else if (ui.page == P_NOTES) {             /* Notes: the window, 8 bars .. 1 (an instrument's: a beat) */
        ne.zoom = (uint8_t)clampi(ne.zoom + d, 0, app.lead ? 3 : 4);
    } else if (ui.page == P_PATTERN || ui.page == P_PATSET)
        pattern_pick(e);
    else if (ui.page == P_STYLE || ui.page == P_STYLE2) {   /* the style browser: all six from the next style */
        style_turn(d);
        touch(3);
    } else if (ui.page == P_TRACK && app.lead) {  /* (a lead's) */
        lead_trk_t *l = sel_lead();
        if ((l->chan & 15u) != 9u) {
            uint8_t was = l->program;
            lsnd_set(&l->program, (l->program / 8 + d) * 8, 0, 127);
            touch(0);
            if (l->program != was)
                sound_preview();
        }
    } else if (ui.page == P_TRACK) {             /* a family of eight, as the GM module */
        arr_trk_t *t = &app.trk[eslot()][proj.trk];
        if ((t->chan & 15u) != 9u) {
            uint8_t was = t->program;
            trk_set(&t->program, (t->program / 8 + d) * 8, 0, 127);
            touch(0);
            if (t->program != was)
                sound_preview();
        }
    }
}

/* ------------------------------------------------------------- lists --- */
/* SEL: the list, on its first action (PLAY FROM ROW, ERASE, COPY, SLOTS near at hand), as many of them as fit shown;
 * SELECT up to the knobs' rows. No actions: its first row */
static void list_open(void)
{
    int a;
    lst.slots = lst.bt = 0;
    lst.open = 1;
    lst.sel = lst.top = 0;
    list_build();
    if (!lst.n) {
        lst.open = 0;
        say_no("LIST", "NOTHING HERE");
        return;
    }
    for (a = 0; a < lst.n && lst.row[a].kind != LK_ACTION && lst.row[a].kind != LK_PICK && lst.row[a].kind != LK_SUB; a++)
        ;
    if (a >= lst.n)
        return;
    lst.sel = (uint8_t)a;
    lst.top = (uint8_t)(lst.n - a >= LIST_SHOWN ? a : lst.n > LIST_SHOWN ? lst.n - LIST_SHOWN : 0);
}
/* SELECT in a list: d rows on (over the MORE heading), the rows shown following */
static void list_move(int d)
{
    int s = lst.sel;
    list_build();
    while (d) {
        int step = d > 0 ? 1 : -1, t = s + step;
        while (t >= 0 && t < lst.n && lst.row[t].kind == LK_MORE)
            t += step;
        if (t < 0 || t >= lst.n)
            break;
        s = t;
        d -= step;
    }
    lst.sel = (uint8_t)s;
    if (lst.sel < lst.top)
        lst.top = lst.sel;
    if (lst.sel == lst.top && lst.top && lst.row[lst.top - 1].kind == LK_MORE)
        lst.top--;                               /* the heading over its row */
    if (lst.sel >= lst.top + LIST_SHOWN)
        lst.top = (uint8_t)(lst.sel - LIST_SHOWN + 1);
}
/* ALGORITHM on a NAME row: the letter at the cursor (a loop's: through songs_write) */
static void name_turn(int32_t e)
{
    char *nm = list_name();
    int loop = ui.page == P_LOOP || ui.page == P_LOOP2, c = ui.name_cur & 7, i = 0;
    const char *set = loop ? LOOP_CHARS : NAME_CHARS;
    int n = loop ? NLOOP_CHARS : NNAME_CHARS;
    if (!nm)
        return;
    while (i < n && set[i] != (nm[c] ? nm[c] : ' '))
        i++;
    i = ((i % n + e) % n + n) % n;
    if (loop)
        songs_write(1);
    for (int j = 0; j < c; j++)                  /* (no end before the letter) */
        if (!nm[j])
            nm[j] = ' ';
    nm[c] = set[i];
    if (loop)
        songs_write(0);
    else
        edited(pslot());
}
/* ALGORITHM in a list: the row's value (a knob's turn, on its page), the letter, the choice */
static void list_change(int32_t e)
{
    int d = e > 0 ? 1 : -1;
    list_build();
    if (!lst.n)
        return;
    switch (lst.row[lst.sel].kind) {
    case LK_KNOB: {
        uint8_t keep = ui.page;
        ui.page = (uint8_t)(lst.row[lst.sel].id >> 2);
        knob(lst.row[lst.sel].id & 3, e);
        ui.page = keep;
        ui.touched = -1;
        break;
    }
    case LK_NAME:
        name_turn(e);
        break;
    case LK_PICK:
        if (lst.row[lst.sel].id == A_STEP)     /* STEP: beat, half, bar (the keys' step writing) */
            app.cstep = (uint8_t)clampi(app.cstep + d, 0, 2);
        else if (lst.row[lst.sel].id == A_USB_AUDIO) {   /* USB AUDIO: follows knob, full (main_fm1.c render_block) */
            if (proj.usb_full != (uint8_t)(d > 0)) {
                proj.usb_full = (uint8_t)(d > 0);
                mark_dirty();
            }
        } else if (lst.row[lst.sel].id == A_PC_AUDIO) {   /* COMPUTER AUDIO: off, on (app_frame: plat_usb_play_gain) */
            if (proj.pc_audio != (uint8_t)(d > 0)) {
                proj.pc_audio = (uint8_t)(d > 0);
                mark_dirty();
            }
        } else if (lst.row[lst.sel].id == A_EASY) {   /* ONE-FINGER CHORDS: off, on */
            if (proj.easy != (uint8_t)(d > 0)) {
                proj.easy = (uint8_t)(d > 0);
                mark_dirty();
            }
        } else if (lst.row[lst.sel].id == A_BT_AUDIO) {   /* BT AUDIO: off, on */
            if (bt.want != (uint8_t)(d > 0))
                bt_audio_set(d > 0);
        } else if (lst.row[lst.sel].id == A_BT_MIDI) {    /* BT MIDI: off, on */
            if (bt.midi != (uint8_t)(d > 0))
                bt_midi_set(d > 0);
        } else if (lst.row[lst.sel].id == A_BT_FORGET) {  /* FORGET: a remembered device */
            int n = 0;
            while (n < 4 && BTA(known)(n, 0))
                n++;
            ui.pick_bt = (uint8_t)(n ? (ui.pick_bt + d + n) % n : 0);
        }
        else if (lst.row[lst.sel].id == A_LOAD_PROG)
            ui.pick_prog = (uint8_t)(((ui.pick_prog + e) % NTEMPLATES + NTEMPLATES) % NTEMPLATES);
        else if (lst.row[lst.sel].id == A_COPY_LEAD) {   /* COPY LD1 TO ROW n: from another row, a step a detent */
            int nr = csong()->nrows, lr = lead_row(), r = ui.pick_lrow;
            if (nr > 1)
                for (int32_t i = e < 0 ? -e : e; i > 0; i--)
                    do
                        r = (r + d + nr) % nr;
                    while (r == lr);
            ui.pick_lrow = (uint8_t)r;
        } else {                                 /* COPY SONG TO: another song, a step a detent */
            int to = ui.pick_song;
            for (int32_t i = e < 0 ? -e : e; i > 0; i--)
                do
                    to = (to + d + ARR_SONGS) % ARR_SONGS;
                while (to == proj.song);
            ui.pick_song = (uint8_t)to;
        }
        break;
    default: break;
    }
}
/* SEL in a list: an action runs; on NAME, the next letter */
static void list_sel(void)
{
    list_build();
    if (!lst.n)
        return;
    if (lst.row[lst.sel].kind == LK_NAME)
        ui.name_cur = (uint8_t)((ui.name_cur + 1) & 7);
    else if (lst.row[lst.sel].kind == LK_SLOT)
        act_free_slot(lst.row[lst.sel].id);
    else if (lst.row[lst.sel].kind == LK_ACTION || lst.row[lst.sel].kind == LK_PICK || lst.row[lst.sel].kind == LK_SUB) {
        action_run(lst.row[lst.sel].id);
    }
}

/* a controller's notes where the keys play the selected track (SEQ, EDIT, Notes): as the keys, any channel, with its
 * velocity; recorded when recording. Each such note's release goes the same way, wherever the page is by then */
static uint32_t ext_held[4];                     /* the notes held on a controller, played as the track */
static int ext_any(void) { return (ext_held[0] | ext_held[1] | ext_held[2] | ext_held[3]) != 0; }
static void ne_key(int note);
static void ne_key_up(void);
static int ext_note(uint32_t t, uint32_t n, uint32_t v)
{
    uint32_t w = n >> 5, m = 1u << (n & 31u);
    if (t == 0x90u && v) {
        if (key_role() != KR_TRACK)
            return 0;
        if (ext_held[w] & m)
            arr_key((int)n, 0, 0);               /* (on again before its release: the first one ends) */
        ext_held[w] |= m;
        arr_key((int)n, 1, (int)v);
        if (ui.page == P_NOTES && !arr_recording && !ui.rec_want)
            ne_key((int)n);
        return 1;
    }
    if (!(ext_held[w] & m))
        return 0;
    ext_held[w] &= ~m;
    arr_key((int)n, 0, 0);
    ne_key_up();
    return 1;
}

static void midi_in(void)
{
    uint32_t pkt;
    while (plat_midi_in(&pkt, 0)) {             /* (USB, the TRS jack, Bluetooth: the same) */
        uint32_t st = (pkt >> 8) & 0xFFu, d1 = (pkt >> 16) & 0x7Fu, d2 = (pkt >> 24) & 0x7Fu, t = st & 0xF0u;
        if (st >= 0xF8u && !proj.clock)
            continue;                            /* internal clock: the clock in ignored */
        if (st == 0xF8u)
            arr_clock(ARR_CLK_TICK);
        else if (st == 0xFAu)
            arr_clock(ARR_CLK_START);
        else if (st == 0xFBu)
            arr_clock(ARR_CLK_CONTINUE);
        else if (st == 0xFCu)
            arr_clock(ARR_CLK_STOP);
        if (st < 0x80u || st >= 0xF0u)
            continue;                            /* sysex and the rest: not for the synth */
        if ((t == 0x90u || t == 0x80u) && ext_note(t, d1, d2))
            continue;
        gm_midi(st, d1, d2);                     /* all 16 channels, as the GM module */
        if (t == 0xC0u && (st & 15u) != 9u)
            proj.program[st & 15u] = (uint8_t)d1;
        else if (t == 0xB0u) {
            uint32_t c = st & 15u;
            if (d1 == 7)
                proj.volume[c] = (uint8_t)d2;
            else if (d1 == 10)
                proj.pan[c] = (uint8_t)d2;
            else if (d1 == 91)
                proj.reverb[c] = (uint8_t)d2;
            else if (d1 == 93)
                proj.chorus[c] = (uint8_t)d2;
        }
    }
}

#include "editor.c"                             /* Notes, the note editor */
static void do_undo(int redo);
static void input(void)
{
    uint32_t btn = plat_buttons(), keys = plat_keys(), ch, i;
    int32_t e, ev[NE];
    ch = btn ^ ui.btn;
    ui.btn = btn;
    if (ch || keys != ui.keys)
        sp_in_t = plat_ms();                     /* (the screen reader: what changes now answers this) */
    for (i = 0; i < NB; i++) {
        uint32_t m = 1u << i;
        int hold = i != B_PLAY;                  /* (on release: unless a key, a knob, a card used it; REC too, so
                                                  * holding it for its card starts nothing) */
        if (!(ch & m))
            continue;
        if (btn & m) {
            ui.any_btn = 1;
            ui.card = 0;                         /* another button: the card goes, the ones held are used */
            ui.btn_used |= btn & ~m;
            ui.btn_used &= ~m;
            ui.btn_t[i] = plat_ms();
            if (i == B_HOME && ui.ask) {         /* a question: HOME pressed, held or not, is no (its release: nothing) */
                ask_end(0);
                ui.btn_used |= m;
                continue;
            }
            if ((i == B_REC || i == B_PLAY) && (btn >> B_HOME & 1u) && !ui.ask) {
                do_undo(i == B_PLAY);            /* HOME + REC: undo, HOME + PLAY: redo (no take, no start) */
                ui.btn_used |= m | 1u << B_HOME;
                continue;
            }
            if (!hold)
                button_down((int)i);
        } else {
            if (ui.card == i + 1u)
                ui.card = 0;                     /* its card: gone, nothing else */
            if (hold && !(ui.btn_used & m))
                button_up((int)i);
        }
    }
    if ((btn & (1u << B_OCTDN | 1u << B_OCTUP)) == (1u << B_OCTDN | 1u << B_OCTUP))
        ui.btn_used |= 1u << B_OCTDN | 1u << B_OCTUP;   /* both: update mode (main loop), not ours */
    holds();
    ch = keys ^ ui.keys;
    ui.keys = keys;
    for (i = 0; i < NKEYS; i++)
        if (ch >> i & 1u) {
            if (keys >> i & 1u) {
                ui.card = 0;                     /* a key with a button held: the combination, no card */
                ui.btn_used |= btn;
                key_down((int)i);
            } else
                key_up((int)i);
        }
    midi_in();
    for (i = 0; i < NE; i++)
        if ((ev[i] = plat_enc((int)i)) != 0) {   /* a knob with a button held: the combination, no card */
            sp_in_t = plat_ms();
            ui.card = 0;
            ui.btn_used |= btn;
        }
    if (btn || keys || ch)
        ui.act_t = plat_ms();
    if (ui.ask)                                  /* a question: SEL yes, HOME no; the knobs change nothing */
        return;
    if ((e = ev[EN_SELECT]) != 0) {
        if (ui.btn >> B_HOME & 1u)               /* HOME held: the tempo */
            set_tempo_hand(csong()->tempo + accel(EN_SELECT, e));
        else if (lst.open)
            list_move(e);                        /* a list: up and down */
        else if (ui.page == P_NOTES)
            ne_select(e);                        /* Notes: the notes (SEL held: the selected one moved) */
        else
            page_turn(e > 0 ? 1 : -1);
    }
    if ((e = ev[EN_ALGO]) != 0) {
        if (lst.open)
            list_change(e);                      /* a list: the value */
        else
            set_track(sel_trk() + (e > 0 ? 1 : -1));   /* (C4, LD1, LD2, D1, ...) */
    }
    if ((e = ev[EN_PRESET]) != 0)
        presets(e);
    for (i = 0; i < 4; i++)
        if ((e = ev[EN_K1 + i]) != 0)
            knob((int)i, e);                     /* (HOME held: used, its release turns no page) */
}

/* ------------------------------------------------------------- lights --- */
/* PLAY's light: 0 off, 1 green (playing), 2 red (recording), 3 red blinking (stopped with a recording armed: PLAY
 * starts it, after its count-in; play_start's test) */
#define ARMED_BLINK_MS 250u
static uint8_t play_led;
static void leds(void)
{
    uint32_t b = 0, k = 0, i;
    int rec = arr_recording || ui.rec_chords || ui.take || ui.song_rec;
    int armed = !arr_playing && (ui.rec_want || arr_recording || ui.take || ui.rec_chords || ui.song_rec);
    uint32_t dim = 0;
    play_led = (uint8_t)(armed ? 3 : arr_playing ? (rec ? 2 : 1) : 0);
    if (arr_playing || (armed && (plat_ms() / ARMED_BLINK_MS & 1u) == 0u))
        b |= 1u << B_PLAY;                       /* (armed: red, on and off, 2 Hz) */
    if (rec)
        b |= 1u << B_REC;
    if (unsaved())
        b |= 1u << B_SAVE;                       /* something to save */
    for (i = 0; i < NPAGE_BTN; i++)
        if (ui.page >= PAGE_BTN[i].first && ui.page < PAGE_BTN[i].first + PAGE_BTN[i].n)
            b |= 1u << PAGE_BTN[i].btn;
    if (ui.page == P_NOTES)
        b |= 1u << B_SEQ;                        /* (Notes: SEQ's page) */
    if (ui.btn >> B_HOME & 1u) {                 /* HOME held: the section (next, else playing) and the loop playing */
        int n = arr_next_sect, s = n >= SEC_INTRO && n <= SEC_FILL ? n : arr_sect, t = arr_loop_now;
        static const int8_t KEY_OF[SEC_FILL + 1] = {-1, 0, 1, 2, 3, 3, 4, 3};   /* SEC_* -> black key */
        if (s >= SEC_INTRO && s <= SEC_FILL)
            k |= 1u << BLACK_K[KEY_OF[s]];
        if (t >= 0 && t < 16)
            k |= 1u << WHITE_K[t];
    } else {
        const song_t *g = csong();
        if (proj.leds)
            k = ui.keys;
        if (song_page() && g->nrows) {           /* SONG: the row's muted tracks' black keys glow dim (END: the last's) */
            const row_t *w = &g->row[app.row < g->nrows ? app.row : g->nrows - 1];
            for (i = 0; i < ARR_ALLTRK; i++)
                if ((i < ARR_TRACKS ? w->mute >> i : w->lmute >> (i - ARR_TRACKS)) & 1u)
                    dim |= 1u << BLACK_K[i];
        }
    }
    {   /* the unlit buttons glow (LEDS 1), the dim keys glow anyway; PLAY lit green, red while recording or armed */
        uint32_t play = 1u << B_PLAY, red = rec || armed;
        uint32_t lit = red ? b : (b & ~play) | (b & play ? LED_PLAY_GREEN : 0u);
        uint32_t glow = proj.leds == 1 ? ((1u << NB) - 1u) & ~b : 0u;
        if (!red)
            glow = (glow & ~play) | (glow & play ? LED_PLAY_GREEN : 0u);
        plat_lights(lit, k, glow, dim & ~k, 2);
    }
}

#define AUTOSAVE_QUIET 4000u
static void autosave(void)                       /* at rest only: a flash write pauses the audio */
{
    if (arr_playing || ui.btn || ui.keys || gm_voices || plat_ms() - ui.act_t < AUTOSAVE_QUIET || save_hold || !unsaved())
        return;
    if (app.save_err && app.err_chg == app.chg)
        return;                                  /* it failed: again only after another change */
    if (save_all() == 0) {
        app.save_err = 0;
        return;
    }
    if (!app.save_err)
        say_no("NOT SAVED", "FLASH ERROR");         /* once, until a save works again */
    app.save_err = 1;
    app.err_chg = app.chg;
}

/* ------------------------------------------------------------- undo --- */
/* the steps: committed at a pause (UNDO_QUIET with nothing held, checked every 8th frame); not while a take records
 * (REC on while playing: the take is one step), except a pattern track's, a step each pass (from the bar recording
 * started on) */
static void undo_tick(void)
{
    int rec = arr_recording || ui.rec_want || ui.rec_chords || ui.take || ui.song_rec;
    if (rec && arr_playing) {
        if (arr_recording && !app.lead) {
            int b = clampi(app.hdr[eslot()].bars, 1, ARR_MAXBARS);
            uint16_t pass = (uint16_t)(arr_rec_bars / b);
            char t[12];
            cat_s(cat_s(t, "PASS "), TRACK_NAME[proj.trk & 7]);
            undo_hint(t);
            if (!ujs.passing) {
                ujs.passing = 1;
                ujs.pass = pass;
            } else if (pass != ujs.pass) {
                ujs.pass = pass;
                undo_commit();
            }
        }
        return;
    }
    ujs.passing = 0;
    if (ui.btn || ui.keys || plat_ms() - ui.act_t < UNDO_QUIET || (ui.frame & 7u))
        return;
    undo_commit();
}

/* what step k changed, in words, from its runs: "L9 CHORD", "ROW 3", "C1 SOUND", "MAIN A NOTES", "LEAD NOTES" */
enum { UN_ROW = 1, UN_NROWS, UN_STYLE, UN_STY, UN_TEMPO, UN_XPOSE, UN_MUTES, UN_LEAD, UN_SONG };
static int un_song(uint32_t o, int *idx)
{
    const uint32_t row = __builtin_offsetof(song_t, row), lead = __builtin_offsetof(song_t, lead);
    if (o >= lead) {
        *idx = (int)((o - lead) / sizeof(lead_trk_t));
        return UN_LEAD;
    }
    if (o >= row) {
        *idx = (int)((o - row) / sizeof(row_t));
        return UN_ROW;
    }
    if (o < __builtin_offsetof(song_t, sty)) {
        *idx = (int)(o / 2u);                    /* (a section's pattern) */
        return UN_STYLE;
    }
    if (o < __builtin_offsetof(song_t, nrows))
        return UN_STY;                           /* (the song's style) */
    if (o == __builtin_offsetof(song_t, nrows))
        return UN_NROWS;
    if (o == __builtin_offsetof(song_t, tempo) || o == __builtin_offsetof(song_t, flags))
        return UN_TEMPO;
    if (o == __builtin_offsetof(song_t, transpose))
        return UN_XPOSE;
    if (o == __builtin_offsetof(song_t, mute))
        return UN_MUTES;
    return UN_SONG;
}
static void undo_name(int k, char *t)
{
    int rg, ax, j, mask = uj_mask(&uj, k);
    uint32_t off, len;
    *t = 0;
    if (mask >> UR_PAT & 1u) {                   /* a pattern: its notes, else a track's sound / type / mixer */
        const uint32_t t0 = __builtin_offsetof(pattern_t, trk), t1 = __builtin_offsetof(pattern_t, nev);
        int trk = -2, field = -1, notes = 0, hdr = 0, s = uj_aux(&uj, k, UR_PAT);
        for (j = 0; uj_run(&uj, k, j, &rg, &ax, &off, &len); j++) {
            uint32_t a = off, b = off + len - 1u;
            if (rg != UR_PAT)
                continue;
            if (b >= t1)
                notes = 1;
            if (a < t0)
                hdr = 1;
            if (b >= t0 && a < t1) {
                uint32_t x = (a < t0 ? t0 : a) - t0, y = (b >= t1 ? t1 - 1u : b) - t0;
                int ta = (int)(x / sizeof(arr_trk_t)), tb = (int)(y / sizeof(arr_trk_t));
                uint32_t fa = x % sizeof(arr_trk_t), fb = y % sizeof(arr_trk_t);
                int f = fa < __builtin_offsetof(arr_trk_t, x) ? 0 : fa < __builtin_offsetof(arr_trk_t, vol) ? 1
                      : fa < __builtin_offsetof(arr_trk_t, mute) ? 2 : 3;
                int g = fb < __builtin_offsetof(arr_trk_t, x) ? 0 : fb < __builtin_offsetof(arr_trk_t, vol) ? 1
                      : fb < __builtin_offsetof(arr_trk_t, mute) ? 2 : 3;
                if (fa >= __builtin_offsetof(arr_trk_t, bright) && fa < __builtin_offsetof(arr_trk_t, flags))
                    f = 2;                       /* (brightness, resonance: the Mixer's tone page) */
                if (fb >= __builtin_offsetof(arr_trk_t, bright) && fb < __builtin_offsetof(arr_trk_t, flags))
                    g = 2;
                trk = ta == tb && (trk == -2 || trk == ta) ? ta : -1;
                field = f == g && (field == -1 || field == f) ? f : 4;
            }
        }
        if (notes)
            cat_s(cat_s(t, SECT_NAME[(s < 0 ? 0 : s) % ARR_NSECT + 1]), " NOTES");
        else if (trk >= 0 && !hdr && field <= 2)
            cat_s(cat_s(t, TRACK_NAME[trk & 7]), field == 0 ? " SOUND" : field == 1 ? " TYPE" : " MIXER");
        else
            cat_s(t, "GROOVE");
        return;
    }
    if (mask >> UR_LOOPS & 1u) {                 /* a loop: its chords, else its length, its name */
        int lp = -2, chords = 0, beat = -2, lenf = 0;
        for (j = 0; uj_run(&uj, k, j, &rg, &ax, &off, &len); j++) {
            uint32_t a = off, b = off + len - 1u, ch = __builtin_offsetof(loop_t, ch);
            int la = (int)(a / sizeof(loop_t)), lb = (int)(b / sizeof(loop_t));
            uint32_t fa = a % sizeof(loop_t), fb = b % sizeof(loop_t);
            if (rg != UR_LOOPS)
                continue;
            lp = la == lb && (lp == -2 || lp == la) ? la : -1;
            if (fb >= ch || la != lb) {
                int ba = fa >= ch ? (int)((fa - ch) / 2u) : 0, bb = fb >= ch ? (int)((fb - ch) / 2u) : -2;
                chords = 1;
                beat = la == lb && ba == bb && (beat == -2 || beat == ba) ? ba : -1;
            }
            if (fa < ch && fa >= __builtin_offsetof(loop_t, bars))
                lenf = 1;
        }
        if (lp < 0)
            cat_s(t, "PROGRESSIONS");
        else
            cat_s(loop_name_l(lp, t), chords ? (beat >= 0 ? " CHORD" : " CHORDS") : lenf ? " LENGTH" : " NAME");
        return;
    }
    if (mask >> UR_SONG & 1u) {                  /* the song: a row, its style, tempo, transpose, mutes, a lead's sound */
        int what = 0, row = -2, sect = -2;
        for (j = 0; uj_run(&uj, k, j, &rg, &ax, &off, &len); j++) {
            int wa, wb, ia = 0, ib = 0;
            if (rg != UR_SONG)
                continue;
            wa = un_song(off, &ia);
            wb = un_song(off + len - 1u, &ib);
            if (wa == UN_NROWS && wb == UN_NROWS)
                continue;                        /* (a row added or gone: named by its row) */
            if ((wa == UN_STYLE || wa == UN_STY) && (wb == UN_STYLE || wb == UN_STY)) {
                /* the sections' patterns (and the song's style): one section's, or the style */
                int one = wa == UN_STYLE && wb == UN_STYLE && ia == ib;
                sect = one && (sect == -2 || sect == ia) ? ia : -1;
                wa = UN_STYLE;
            } else if (wa == UN_ROW && wb == UN_ROW) {
                row = ia == ib && (row == -2 || row == ia) ? ia : -1;
            } else if (wa != wb || ia != ib)
                wa = UN_SONG;
            what = !what || what == wa ? wa : UN_SONG;
        }
        if (!what)
            what = UN_ROW;                       /* (only the row count: a row gone) */
        switch (what) {
        case UN_ROW:
            if (row >= 0)
                itoa_u((uint32_t)row + 1u, cat_s(t, "SECTION "));
            else
                cat_s(t, "SECTIONS");
            break;
        case UN_STYLE:
            if (sect >= 0)
                cat_s(cat_s(t, SECT_NAME[sect % ARR_NSECT + 1]), " STYLE");
            else
                cat_s(t, "STYLE");
            break;
        case UN_TEMPO: cat_s(t, "TEMPO"); break;
        case UN_XPOSE: cat_s(t, "TRANSPOSE"); break;
        case UN_MUTES: cat_s(t, "MUTES"); break;
        case UN_LEAD: cat_s(t, "MELODY SOUND"); break;
        default: cat_s(t, "SONG"); break;
        }
        return;
    }
    cat_s(t, "MELODY NOTES");
}

/* HOME + REC (redo 0), HOME + PLAY (1): the step before (after) the state now taken back (put back), while playing
 * too, recording or not. Through the same rules as an edit: the loops, rows and lead notes inside arr_edit, a pattern
 * copied, swapped and stored (arr_store_pattern: again when recorded into meanwhile), the slots whose pattern number
 * changed loaded again (the pattern a step took for a style's section: its notes swapped back in). What changed is
 * unsaved after, so autosave keeps it */
/* each section's lead notes (both melodies), hashed: where an undo changed them */
static void lead_rows_hash(uint32_t *h)
{
    for (int r = 0; r < ARR_ROWS; r++)
        h[r] = 2166136261u;
    for (uint32_t i = 0; i < leads.n; i++) {
        const lead_ev_t *e = lead_at_c(&leads, i);
        if (e->row < ARR_ROWS)
            h[e->row] = hash(hash(h[e->row], lead_pos(e) | (uint32_t)lead_trk(e) << 24), e->note | lead_len(e) << 8);
    }
}
static void do_undo(int redo)
{
    int k, mask, s = -1;
    song_t was;
    uint16_t lwas[ARR_LOOP_BEATS];
    uint32_t lh[ARR_ROWS];
    char t[24];
    edits_flush();
    undo_commit();                               /* what was just done is a step too */
    k = redo ? uj_redo_at(&uj) : uj_undo_at(&uj);
    if (k < 0) {
        say_no(redo ? "NOTHING TO REDO" : "NOTHING TO UNDO", 0);
        return;
    }
    mask = uj_mask(&uj, k);
    t[0] = 0;
    uj_label_of(&uj, k, t);
    if (!t[0])
        undo_name(k, t);
    if (mask >> UR_PAT & 1u) {                   /* the pattern first: it may have to wait (then nothing changes) */
        int ok = 0;
        uint8_t *sh;
        s = uj_aux(&uj, k, UR_PAT) % ARR_NSECT;
        if (app.slot_buf[s] >= 0) {              /* (a QY70 section playing: as a pattern, as slot_own makes it) */
            arr_pattern_copy(s, &scratch);
            arr_load_pattern(s, &scratch);
            app.slot_buf[s] = -1;
        }
        sh = ujs.slot == s ? (uint8_t *)&uj_pat : 0;
        for (int tries = 0; tries < 8 && !ok; tries++) {
            uint16_t d = arr_pattern_copy(s, &scratch);
            uj_apply(&uj, k, UR_PAT, (uint8_t *)&scratch, sh);
            if (pattern_valid(&scratch) && arr_store_pattern(s, &scratch, d))
                ok = 1;
            else
                uj_apply(&uj, k, UR_PAT, (uint8_t *)&scratch, sh);   /* (twice: as it was) */
        }
        if (!ok) {
            say_no(redo ? "REDO" : "UNDO", "NOT NOW");
            return;
        }
        slot_cache(s, &scratch);
        app.edit_pend &= (uint8_t)~(1u << s);
        app.edited[s] = 1;                       /* (saved: into its user pattern, if it plays one) */
    }
    was = *csong();
    memcpy(lwas, sloops.loop[app.loop % ARR_LOOPS].ch, sizeof lwas);
    if (mask >> UR_LEADS & 1u)
        lead_rows_hash(lh);
    if (mask & (1u << UR_SONG | 1u << UR_LOOPS | 1u << UR_LEADS)) {
        songs_write(1);                          /* (the rows, the loops and the lead notes: the render reads them) */
        ui.row_marks = 0;                        /* (the rows may move: the sections marked to go kept, unmarked) */
        arr_rows_skip(ui.marks_sent = 0);
        uj_apply(&uj, k, UR_SONG, (uint8_t *)csong(), (uint8_t *)&uj_song);
        uj_apply(&uj, k, UR_LOOPS, (uint8_t *)sloops.loop, (uint8_t *)uj_loops);
        if (uj_apply(&uj, k, UR_LEADS, (uint8_t *)&leads, uj_leads)) {
            leads_index(&leads);
            leads.gen++;
        }
        songs_write(0);
    }
    uj_moved(&uj, redo);
    {   /* the view goes where it changed (the page's flash shows it there): the progression's cursor to the first beat
         * that came back, SONG's cursor to the first section (a melody's notes: their section) */
        const song_t *g = csong();
        const loop_t *l = &sloops.loop[app.loop % ARR_LOOPS];
        int f = -1, j;
        for (j = 0; j < ARR_LOOP_BEATS && f < 0; j++)
            if (l->ch[j] != lwas[j])
                f = j;
        if (f >= 0) {
            app.cbeat = (uint8_t)f;
            cursor_clamp();
        }
        f = -1;
        for (j = 0; j < ARR_ROWS && f < 0; j++)
            if ((j < g->nrows) != (j < was.nrows) || (j < g->nrows && memcmp(&g->row[j], &was.row[j], sizeof(row_t))))
                f = j;
        if (f < 0 && (mask >> UR_LEADS & 1u)) {
            uint32_t now[ARR_ROWS];
            lead_rows_hash(now);
            for (j = 0; j < ARR_ROWS && f < 0; j++)
                if (now[j] != lh[j])
                    f = j;
        }
        if (f >= 0) {
            app.row = (uint8_t)(f < g->nrows ? f : g->nrows);
            ui.row_follow = 0;
        }
    }
    {
        song_t *g = csong();
        for (int j = 0; j < ARR_NSECT; j++)      /* a slot given another pattern: loaded (the style's again) */
            if (was.style[j] != g->style[j] && (j != s || g->style[j] >= ARR_USER_PATTERNS)) {
                slot_load(j, g->style[j]);
                if (ujs.slot == j)
                    arr_pattern_copy(j, &uj_pat);
            }
        if (g->tempo != was.tempo)
            arr_set_tempo(g->tempo);
        if (g->transpose != was.transpose)
            arr_set_transpose(g->transpose);
        if (g->mute != was.mute)
            mutes_apply();
        if (memcmp(g->lead, was.lead, sizeof g->lead))
            lead_sounds_sync();
        if (app.row > g->nrows)
            app.row = g->nrows;
    }
    if (mask >> UR_LEADS & 1u) {                 /* the lead parts saved again; a part with notes again gets a slot */
        for (int p = 0; p < LEAD_PARTS; p++)
            if (leads.part[p].n && app.lslot[p] < 0) {
                int f = pattern_free();
                if (f < 0) {
                    say_noslot("MEMORY FULL", "MELODY NOT KEPT");
                    break;
                }
                app.lslot[p] = (int8_t)f;
            }
        app.ldirty = (1u << LEAD_PARTS) - 1u;
    }
    app.gen++;
    app.chg++;
    ui.act_t = plat_ms();
    say(redo ? "REDO" : "UNDO", t);
}

/* ============================================================ screen reader === */
/* The screen as text for a screen reader on the computer (announce.c; fm1-reader): a page once it settles, with its
 * knobs; a knob's value as it turns (or what a button, an encoder changed on the page); a list's row; a help card; a
 * question; HOME held; the chord the keys play; play and stop; and every message (say). WHERE (the reader asks, or it
 * has just started listening) is everything on the screen, then (a frame at a time) the progression's chords or the
 * song's sections, then what the controls do here. What changes by itself while playing (the bar, the section, the
 * chord) is said only on WHERE. The screen's own words are sent (firmware/words.tsv says them in full); chord and note
 * names are put in words here ("Bb" and "Ab" are also "BB" and "AB" to the words file, which ignores capitals). Nothing
 * is built while no reader listens. */
#define SP_IN_MS 400u                           /* a value that changes this soon after an input answers it */
static struct {
    uint32_t page, trk;                         /* what is in front, hashed (the page, a list, a card ...); the instrument */
    uint32_t kh[4], lh;                         /* the knobs' names and values, the list's row, hashed */
    int16_t lsel;
    int16_t tempo;
    int8_t playing;
    uint8_t started, step;                      /* WHERE's next part (1 the details, 2 the controls), 0 none */
} sp PLAT_POOL;
static char sp_buf[ANN_MAX + 1] PLAT_POOL;
static uint32_t sp_n;

static void sp_cat(const char *s)
{
    while (s && *s && sp_n < ANN_MAX)
        sp_buf[sp_n++] = *s++;
    sp_buf[sp_n] = 0;
}
static void sp_int(int v)
{
    char b[12];
    if (v < 0) {
        sp_cat("minus ");
        v = -v;
    }
    itoa_u((uint32_t)v, b);
    sp_cat(b);
}
static void sp_end(const char *s)               /* a sentence's end: ". " (none after a mark already there) */
{
    while (sp_n && sp_buf[sp_n - 1] == ' ')
        sp_n--;
    sp_buf[sp_n] = 0;
    if (sp_n && sp_buf[sp_n - 1] != '.' && sp_buf[sp_n - 1] != '?' && sp_buf[sp_n - 1] != ':')
        sp_cat(s);
    else if (sp_n)
        sp_cat(" ");
}
/* the screen's text: its crumbs ("S1>Pop") and parts ("S1: Groove A|Funk") as a list ("S1, Pop"); a message's arrow
 * ("S1 > S2 copied") "to"; "POP'S" Pop's */
static void sp_text(const char *s)
{
    for (const char *s0 = s; s && *s && sp_n < ANN_MAX; s++)
        if (*s == '>' && s > s0 && s[-1] == ' ' && s[1] == ' ')
            sp_cat("to");
        else if (*s == '>' || *s == '|')
            sp_cat(", ");
        else if (*s == 'S' && s > s0 && s[-1] == '\'' && !(s[1] >= 'A' && s[1] <= 'Z'))
            sp_buf[sp_n++] = 's';
        else if (*s != ' ' || (sp_n && sp_buf[sp_n - 1] != ' '))
            sp_buf[sp_n++] = *s;
    while (sp_n && sp_buf[sp_n - 1] == ' ')
        sp_n--;
    sp_buf[sp_n] = 0;
}
static const char *const SP_NOTE[12] = {"C", "C sharp", "D", "E flat", "E", "F", "F sharp", "G", "A flat", "A", "B flat",
                                         "B"};
/* a note's name in words: "Bb3" B flat 3, "C#" C sharp, "C3" C 3 (not the instrument C3); anything else as it is */
static void sp_note(const char *s)
{
    int k = 1, ok = s[0] >= 'A' && s[0] <= 'G';
    if (ok && (s[1] == '#' || s[1] == 'b'))
        k = 2;
    for (int j = k; ok && s[j]; j++)
        ok = (s[j] >= '0' && s[j] <= '9') || (s[j] == '-' && j == k);
    if (!ok) {
        sp_text(s);
        return;
    }
    sp_buf[sp_n < ANN_MAX ? sp_n++ : sp_n] = s[0];
    sp_buf[sp_n] = 0;
    if (k == 2)
        sp_cat(s[1] == '#' ? " sharp" : " flat");
    if (s[k]) {
        sp_cat(s[k] == '-' ? " minus " : " ");
        sp_cat(s + k + (s[k] == '-'));
    }
}
/* a chord in words: "F sharp minor seven flat five", "B flat major over C" */
static const char *const SP_TYPE[CH_NTYPES] = {
    "major", "add nine", "major seventh", "major ninth", "sixth", "augmented", "seventh", "ninth", "seventh sharp nine",
    "seventh flat nine", "thirteenth", "seventh flat thirteen", "seventh sharp eleven", "seventh sharp five",
    "seventh suspended fourth", "suspended fourth", "minor", "minor add nine", "minor seventh", "minor ninth",
    "minor eleventh", "minor sixth", "minor major seventh", "minor seven flat five", "diminished", "none"};
static void sp_chord(chord_t c)
{
    if (c.type >= CH_NONE) {
        sp_cat("no chord");
        return;
    }
    sp_cat(SP_NOTE[c.root % 12u]);
    sp_cat(" ");
    sp_cat(SP_TYPE[c.type]);
    if (c.bass != CH_NOBASS && c.bass % 12u != c.root % 12u) {
        sp_cat(" over ");
        sp_cat(SP_NOTE[c.bass % 12u]);
    }
}
/* the chord the keys just played (chord_keys): its name, at once */
static void sp_chord_keys(const uint8_t *n, int cnt)
{
    chord_t c;
    if (!ann_on() || !keys_chord(n, cnt, &c))
        return;
    sp_n = 0;
    sp_chord(chord_shift(c, xpose_now()));      /* (as heard: the engine moves the keys' chords too) */
    ann_say(sp_buf, 0, ANN_NOW);
    sp_said = 1;
}
/* a section a white key added on Song (song_tap): "Section 2 added: P2 Ballad, A" (the screen shows it in its place) */
static void sp_section_added(int r)
{
    const song_t *g = csong();
    char t[24];
    if (!ann_on() || r < 0 || r >= g->nrows)
        return;
    sp_n = 0;
    sp_cat("Section ");
    sp_int(r + 1);
    sp_cat(" added: ");
    loop_label(g->row[r].loop % ARR_LOOPS, t);
    sp_text(t);
    sp_cat(", ");
    sp_text(ROW_SECT_NAME[g->row[r].sect % ROW_NSECT]);
    ann_say(sp_buf, 0, ANN_NOW);
    sp_said = 1;
}
/* a message (say): "a b" as written (the screen's are upper case, cut to fit); "UPDATE MODE IN 3..": the dots are for
 * the eye */
static void sp_msg(const char *a, const char *b, uint32_t flags)
{
    char t[100];
    uint32_t i, k = 0;
    if (!ann_on())
        return;
    for (i = 0; i < 48u && a && a[i]; i++)
        t[k++] = a[i];
    if (b && b[0] && k)
        t[k++] = ' ';
    for (i = 0; i < 48u && b && b[i]; i++)
        t[k++] = b[i];
    while (k && t[k - 1] == '.')
        k--;
    t[k] = 0;
    sp_n = 0;
    sp_text(t);
    ann_say(sp_buf, 0, flags);
    sp_said = 1;
}
/* a knob's value in words: notes, chord types, the grid, pan, the length of a note */
static int sp_same(const char *a, const char *b) { return same(a, b); }
static void sp_grid(const char *v)
{
    static const char *const SAID[ARR_NQ] = {"eighth", "eighth triplet", "sixteenth", "sixteenth triplet", "thirty-second",
                                             "off"};
    for (int i = 0; i < ARR_NQ; i++)
        if (sp_same(v, GRID_NAME[i])) {
            sp_cat(SAID[i]);
            return;
        }
    sp_text(v);
}
static void sp_frac(const char *v)              /* Notes' LENGTH in beats: "1 1/2" one and a half beats, "1/4" a quarter */
{
    static const char *const ONE[17] = {0, 0, "a half", "a third", "a quarter", "a fifth", "a sixth", 0, "an eighth", 0, 0, 0,
                                        "a twelfth", 0, 0, 0, "a sixteenth"};
    static const char *const MANY[17] = {0, 0, "halves", "thirds", "quarters", "fifths", "sixths", 0, "eighths", 0, 0, 0,
                                         "twelfths", 0, 0, 0, "sixteenths"};
    uint32_t w = 0, num = 0, den = 0;
    const char *p = v;
    while (*p >= '0' && *p <= '9')
        w = w * 10u + (uint32_t)(*p++ - '0');
    if (*p == '/') {                            /* (no whole beats: the number was the fraction's) */
        num = w;
        w = 0;
        p++;
        while (*p >= '0' && *p <= '9')
            den = den * 10u + (uint32_t)(*p++ - '0');
    } else if (*p == ' ') {
        p++;
        while (*p >= '0' && *p <= '9')
            num = num * 10u + (uint32_t)(*p++ - '0');
        if (*p == '/')
            p++;
        while (*p >= '0' && *p <= '9')
            den = den * 10u + (uint32_t)(*p++ - '0');
    }
    if (*p || (num && (!den || den > 16u || !ONE[den]))) {   /* (a fraction with no word: as numbers) */
        if (*p || !num) {
            sp_text(v);
            return;
        }
    }
    if (w || !num) {
        sp_int((int)w);
        if (num)
            sp_cat(" and ");
    }
    if (!w && num == 1u && den == 2u) {
        sp_cat("half a beat");
        return;
    }
    if (num && den <= 16u && ONE[den]) {
        if (num == 1u)
            sp_cat(ONE[den]);
        else {
            sp_int((int)num);
            sp_cat(" ");
            sp_cat(MANY[den]);
        }
    } else if (num) {
        sp_int((int)num);
        sp_cat(" over ");
        sp_int((int)den);
    }
    sp_cat(w > 1u || (w == 1u && num) || (!w && !num) ? " beats" : w == 1u ? " beat" : " of a beat");
}
static void sp_place(const char *v)             /* Notes' PLACE "2.1.3": bar 2 beat 1 step 3 */
{
    static const char *const W[3] = {"bar ", " beat ", " step "};
    int part = 0;
    if (!(*v >= '0' && *v <= '9')) {
        sp_text(v);
        return;
    }
    sp_cat(W[0]);
    for (; *v && sp_n < ANN_MAX; v++)
        if (*v == '.') {
            if (++part < 3)
                sp_cat(W[part]);
        } else
            sp_buf[sp_n++] = *v;
    sp_buf[sp_n] = 0;
}
static void sp_value(int page, int i, const knob_t *k)
{
    const char *v = k->val;
    if (page == P_LOOP && i == 3 && !sp_same(v, "-")) {   /* the chord's type: "maj", "m7(b5)" */
        for (int t = 0; t < CH_NTYPES; t++)
            if (sp_same(v, t == CH_MAJ ? "maj" : chord_type_name(t))) {
                sp_cat(SP_TYPE[t]);
                return;
            }
    }
    if (page == P_PATSET && i == 3) {           /* a letter of the name: "_" none yet */
        if (v[0] >= 'a' && v[0] <= 'z')
            sp_cat("small ");
        sp_cat(v[0] == '_' || v[0] == ' ' ? "blank" : v[0] == '-' ? "dash" : v[0] == '#' ? "sharp sign" : v);
        return;
    }
    if (sp_same(v, "-")) {
        sp_cat("none");
        return;
    }
    if (page == P_PATTERN && i == 0) {
        sp_grid(v);
        return;
    }
    if (page == P_NOTES && i == 0) {
        sp_place(v);
        return;
    }
    if (page == P_NOTES && i == 2) {
        sp_frac(v);
        return;
    }
    if (page == P_MIXER && i == 1) {            /* PAN: "C", "L12", "R12" */
        if (v[0] == 'C' && !v[1])
            sp_cat("center");
        else {
            sp_cat(v[0] == 'L' ? "left " : "right ");
            sp_cat(v + 1);
        }
        return;
    }
    sp_note(v);
}
static void sp_knob(int page, int i, const knob_t *k)   /* "Tempo 120", "Root B flat" */
{
    sp_text(k->name);
    sp_cat(" ");
    sp_value(page, i, k);
}

/* the footer's and the encoders' parts in sentences: "KEYS chords|REC write" -> "keys: chords. REC: write." */
static void sp_parts(const char *s)
{
    while (*s) {
        uint32_t n = 0, c = ctl_len(s), colon = 0;
        while (s[n] && s[n] != '|')
            n++;
        for (uint32_t j = c; j < n; j++)
            colon |= s[j] == ':';
        if (c) {
            for (uint32_t a = 0, j = 0; j <= c; j++)
                if (j == c || s[j] == '+') {
                    char w[8];
                    uint32_t m = j - a < 7u ? j - a : 7u;
                    for (uint32_t q = 0; q < m; q++)
                        w[q] = s[a + q];
                    w[m] = 0;
                    if (a)
                        sp_cat(" and ");
                    sp_cat(sp_same(w, "KEYS") ? "keys" : sp_same(w, "WHITE") ? "white keys" : sp_same(w, "BLACK") ? "black keys"
                           : sp_same(w, "PRESET") ? "PRESETS" : w);
                    a = j + 1;
                }
            if (!colon)
                sp_cat(":");
        }
        for (uint32_t j = c; j < n && sp_n < ANN_MAX; j++)
            sp_buf[sp_n++] = s[j];
        sp_buf[sp_n] = 0;
        sp_end(". ");
        s += n;
        if (*s == '|')
            s++;
    }
}

/* where we are: the page's name ("Progression, page 2 of 2"), whose (the tag: "S1, P3 Verse"), the knobs */
static void sp_page(void)
{
    int g = page_group(ui.page), n = ui.page == P_NOTES ? 1 : group_n(g), d = ui.page - PAGE_BTN[g].first;
    char t[80];
    knob_t k[4];
    int any = 0;
    sp_cat(PAGE_NAME[ui.page]);
    if (n > 1) {
        sp_cat(", page ");
        sp_int(d + 1);
        sp_cat(" of ");
        sp_int(n);
    } else
        sp_cat(" page");
    page_tag(t);
    if (*t) {
        sp_cat(". ");
        sp_text(t);
    }
    page_knobs(k);
    for (int i = 0; i < 4; i++)
        if (k[i].name) {
            sp_cat(any++ ? ", " : ": ");
            sp_knob(ui.page, i, &k[i]);
        }
}
/* the main band, briefly: HOME's section, place and chord; Setup's bank; Status's numbers */
static void sp_main(void)
{
    const song_t *g = csong();
    if (ui.page == P_HOME) {
        place_t pl;
        int slot = sect_slot(arr_sect), next = arr_next_sect, mine = home_place(&pl), alone;
        alone = pl.loop < 0;
        sp_cat(SECT_NAME[slot + 1]);
        if (g->style[slot] < ARR_USER_PATTERNS)
            sp_cat(" (edited)");
        if (next >= SEC_INTRO && next <= SEC_FILL) {
            sp_cat(", next ");
            sp_cat(SECT_NAME[next]);
        }
        if (app.mode == ARR_SONG && g->nrows) {
            uint32_t r = arr_playing ? arr_row : 0u;
            if (r < g->nrows) {
                sp_cat(", section ");
                sp_int((int)r + 1);
                sp_cat(" of ");
                sp_int(g->nrows);
            }
        }
        sp_end(". ");
        if (app.mode == ARR_FREE && !app.played)
            sp_cat(proj.easy & 1u ? "Play a key for a chord" : "Play three keys for a chord");
        else if (alone || mine || arr_override || arr_playing) {
            sp_cat("Chord ");
            sp_chord(arr_chord_unpack(pl.chord));
        }
        sp_end(". ");
        if (app.mode == ARR_SONG && !g->nrows)
            sp_cat("No sections yet: add them on Song");
        else if (alone)
            sp_cat("The band follows your chords");
        else if (arr_playing && arr_sect == SEC_INTRO)
            sp_cat("The progression starts after the Intro");
    } else if (ui.page == P_LOOP || ui.page == P_LOOP2) {
        const loop_t *l = &sloops.loop[app.loop % ARR_LOOPS];
        if (!l->bars)
            sp_cat("Empty");
        else {
            sp_int(l->bars);
            sp_cat(l->bars == 1 ? " bar of " : " bars of ");
            sp_int(l->beats ? l->beats : 4);
            sp_cat(" beats");
        }
    } else if (song_page()) {
        sp_int(g->nrows);
        sp_cat(g->nrows == 1 ? " section" : " sections");
    } else if (ui.page == P_PATTERN || ui.page == P_PATSET) {
        int s = pslot();
        sp_int(app.hdr[s].bars);
        sp_cat(app.hdr[s].bars == 1 ? " bar" : " bars");
    } else if (ui.page == P_SETUP) {
        char t[16];
        char a[24];
        if (!arr_styles_there())                 /* (as the page's last row) */
            sp_cat("Factory styles: not installed");
        else {
            bank_text(t);
            sp_cat("QY70 styles: ");
            sp_cat(t);
        }
        bt_adev_text(a);                         /* (Bluetooth, from Setup's list) */
        sp_cat(". Bluetooth audio: ");
        sp_cat(bt.want ? a : "off");
        sp_cat(bt.midi ? ". Bluetooth MIDI on" : ". Bluetooth MIDI off");
    } else if (ui.page == P_PANEL) {
        sp_cat("CPU ");
        sp_int((int)plat_cpu_pct());
        sp_cat(" percent, voices ");
        sp_int((int)gm_voices);
        sp_cat(", dropouts ");
        sp_int((int)plat_xruns());
        sp_cat(", synth memory ");                 /* (as the page: KB taken of the pool's) */
        sp_int((int)((gm_mem_used() + 1023u) / 1024u));
        sp_cat(" of ");
        sp_int((int)(gm_mem_size() / 1024u));
        sp_cat(" kilobytes. Polly " GM_VERSION);
    }
}
/* what the header says besides the page: playing or not, recording, the tempo, unsaved, the battery */
static void sp_state(void)
{
    sp_cat(arr_playing ? "Playing" : "Stopped");
    if (arr_recording || ui.rec_chords || ui.take || ui.song_rec)
        sp_cat(", recording");
    if (ui.page != P_HOME) {
        if (arr_ext)
            sp_cat(", external clock");
        else {
            sp_cat(", tempo ");
            sp_int(csong()->tempo);
        }
    }
    if (unsaved())
        sp_cat(", unsaved");
    if (ts.on)
        sp_cat(", test session");
    if (batt_words(batt())) {
        sp_cat(", ");
        sp_cat(batt_words(batt()));
    }
}
/* a list's row and its place: "Tempo 120, 2 of 9" (MORE, a heading, not counted) */
static void sp_row(void)
{
    int k = 0, n = 0, i = lst.sel;
    const char *v = lst.row[i].val;
    for (int j = 0; j < lst.n; j++)
        if (lst.row[j].kind != LK_MORE) {
            n++;
            if (j <= i)
                k = n;
        }
    switch (lst.row[i].kind) {
    case LK_KNOB: {
        knob_t kb;
        memset(&kb, 0, sizeof kb);
        kb.name = lst.row[i].name;
        cat_s(kb.val, v);
        sp_knob(lst.row[i].id >> 2, lst.row[i].id & 3, &kb);
        break;
    }
    case LK_NAME: {                             /* "Letters Verse, letter 2 is E" */
        int e = 8, c = ui.name_cur & 7;
        sp_text(lst.row[i].name);
        while (e && (v[e - 1] == ' ' || !v[e - 1]))
            e--;
        sp_cat(" ");
        if (!e)
            sp_cat("blank");
        for (int j = 0; j < e && sp_n < ANN_MAX; j++)
            sp_buf[sp_n++] = v[j];
        sp_buf[sp_n] = 0;
        sp_cat(", letter ");
        sp_int(c + 1);
        sp_cat(" is ");
        {
            char one[2] = {v[c], 0};
            if (v[c] >= 'a' && v[c] <= 'z')
                sp_cat("small ");               /* (a name's letters are mixed case: "Verse") */
            sp_cat(v[c] == ' ' || !v[c] ? "blank" : v[c] == '-' ? "dash" : v[c] == '#' ? "sharp sign" : one);
        }
        break;
    }
    case LK_SLOT:                               /* "place 3, S1: Groove A (edited)|Funk" */
        sp_cat("Place ");
        sp_int(lst.row[i].id + 1);
        sp_cat(", ");
        sp_text(lst.row[i].name);
        break;
    default: {
        uint32_t nl = slen(lst.row[i].name), vl = slen(v);
        sp_text(lst.row[i].name);
        if (*v && !(vl <= nl && same(lst.row[i].name + nl - vl, v))) {   /* ("PLAY FROM SECTION 3", "3": once) */
            sp_cat(" ");
            if (lst.row[i].kind == LK_ACTION && lst.row[i].id == A_QUANT_LEAD_ROW)
                sp_grid(v);
            else
                sp_text(v);
        }
        if (lst.row[i].kind == LK_SUB)
            sp_cat(", a list");
        else if (lst.row[i].kind == LK_ACTION)
            sp_cat(", action");
        break;
    }
    }
    sp_cat(", ");
    sp_int(k);
    sp_cat(" of ");
    sp_int(n);
}
static int sp_list(void) { return lst.open && lst.n && !ui.card && !home_shown(); }
/* what is in front: a question, a help card, HOME held, a list, or the page (all: everything on the screen) */
static void sp_front(int all)
{
    sp_n = 0;
    sp_buf[0] = 0;
    if (ui.ask) {                               /* "CLEAR P3? SEL: yes. HOME: no." */
        sp_text(ui.ask_q);
        sp_end(". ");
        sp_parts(ui.ask_foot ? ui.ask_foot : "SEL yes|HOME no");
    } else if (ui.card) {                       /* "REC button. Write chords. ..." */
        int c = card_find(ui.card - 1);
        sp_cat(BTN_LABEL[(ui.card - 1) % NB]);
        sp_cat(" button");
        if (c >= 0) {
            sp_end(". ");
            sp_cat(CARD[c].title);
            sp_end(". ");
            sp_cat(CARD[c].l1);
            if (CARD[c].l2) {
                sp_end(". ");
                sp_cat(CARD[c].l2);
            }
        }
    } else if (home_shown()) {
        sp_cat("HOME held: white keys pick a progression, black keys 1 to 5 the Intro, Groove A, Groove B, a Fill, the "
               "Ending. REC: undo. PLAY: redo. SELECT: tempo. PRESETS: song");
    } else if (sp_list()) {
        if (lst.bt)                             /* AUDIO DEVICE's: "Audio devices list." */
            sp_cat("Audio devices list. ");
        else if (lst.slots) {                   /* MEMORY: "Memory list, 9 of 16 used." */
            int used = 0;
            for (int i = 0; i < ARR_USER_PATTERNS; i++)
                used += slot_kind[i] != SLOT_NONE;
            sp_cat("Memory list, ");
            sp_int(used);
            sp_cat(" of 16 used. ");
        } else {
            int g = page_group(ui.page);
            sp_cat(PAGE_NAME[ui.page == P_HOME || ui.page == P_NOTES ? ui.page : PAGE_BTN[g].first]);
            sp_cat(" list. ");
        }
        sp_row();
        return;                                 /* (a row ends with its place: "4 of 20") */
    } else {
        sp_page();
        if (all) {
            sp_end(". ");
            sp_state();
            sp_end(". ");
            sp_main();
        }
    }
    sp_end(".");
    while (sp_n && sp_buf[sp_n - 1] == ' ')
        sp_n--;
    sp_buf[sp_n] = 0;
}
/* WHERE's details: the progression's chords ("P3 Verse: bar 1 C major, bar 2 beat 3 G seventh"), the song's sections
 * ("Section 1: P1, A, 2 times"), HOME held's progressions; the rest of the screen, a message of its own */
static void sp_details(void)
{
    const song_t *g = csong();
    char t[24];
    int lp = -1;
    sp_n = 0;
    sp_buf[0] = 0;
    if (ui.ask || ui.card || sp_list())
        return;
    if (home_shown()) {
        int empty = 0;
        sp_cat("Progressions: ");
        for (int i = 0; i < ARR_LOOPS; i++)
            if (sloops.loop[i].bars) {
                loop_label(i, t);
                sp_text(t);
                sp_cat(", ");
            } else
                empty++;
        sp_int(empty);
        sp_cat(" empty.");
        return;
    }
    if (ui.page == P_SETUP) {                   /* what each knob does, as the page says it once one is turned */
        for (int k = 0; k < 4; k++) {
            const char *nm, *what;
            setup_says(k, &nm, &what);
            sp_cat(nm);
            sp_cat(": ");
            sp_cat(what);
            sp_cat(" ");
        }
        return;
    }
    if (ui.page == P_LOOP || ui.page == P_LOOP2 || (ui.page == P_HOME && app.mode == ARR_LOOP))
        lp = app.loop % ARR_LOOPS;
    if (lp >= 0) {
        const loop_t *l = &sloops.loop[lp];
        int bpb = l->beats ? l->beats : 4, len = loop_len(l), any = 0, xp = xpose_now();
        loop_label(lp, t);
        sp_text(t);
        sp_cat(": ");
        for (int b = 0; b < len && b < ARR_LOOP_BEATS && sp_n < ANN_MAX; b++)
            if (l->ch[b] != LC_SAME) {
                if (any++)
                    sp_cat(", ");
                sp_cat("bar ");
                sp_int(b / bpb + 1);
                if (b % bpb) {
                    sp_cat(" beat ");
                    sp_int(b % bpb + 1);
                }
                sp_cat(" ");
                sp_chord(chord_shift(lc_unpack(l->ch[b]), xp));
            }
        if (!any)
            sp_cat("no chords yet");
        sp_cat(".");
        return;
    }
    if (song_page() || (ui.page == P_HOME && app.mode == ARR_SONG)) {
        if (!g->nrows) {
            sp_cat("No sections yet.");
            return;
        }
        for (int r = 0; r < g->nrows && r < ARR_ROWS && sp_n < ANN_MAX; r++) {
            const row_t *w = &g->row[r];
            sp_cat("Section ");
            sp_int(r + 1);
            sp_cat(": ");
            loop_label(w->loop % ARR_LOOPS, t);
            sp_text(t);
            sp_cat(", ");
            sp_text(ROW_SECT_NAME[w->sect % ROW_NSECT]);
            if (w->rep > 1) {
                sp_cat(", ");
                sp_int(w->rep);
                sp_cat(" times");
            }
            sp_cat(". ");
        }
        while (sp_n && sp_buf[sp_n - 1] == ' ')
            sp_n--;
        sp_buf[sp_n] = 0;
    }
}
/* WHERE's last part: what the keys and the encoders do here (the footer, the encoders' line) */
static void sp_controls(void)
{
    char t[64];
    sp_n = 0;
    sp_buf[0] = 0;
    if (ui.ask || ui.card || home_shown())
        return;
    page_footer(t);
    sp_parts(t);
    if (!sp_list()) {
        enc_line(t);
        sp_parts(t);
    }
    while (sp_n && sp_buf[sp_n - 1] == ' ')
        sp_n--;
    sp_buf[sp_n] = 0;
}

static uint32_t sp_hash_s(uint32_t h, const char *s)
{
    while (s && *s)
        h = hash(h, (uint8_t)*s++);
    return h;
}
static uint32_t sp_page_sig(void)               /* what is in front: the page, a list, a card, a question, HOME held */
{
    uint32_t h = hash(2166136261u, ui.page);
    h = hash(h, (uint32_t)sp_list() | (uint32_t)lst.slots << 1 | (uint32_t)home_shown() << 2 | (uint32_t)ui.card << 3 |
                    (uint32_t)ui.ask << 8);
    return ui.ask ? sp_hash_s(h, ui.ask_q) : h;
}
static uint32_t sp_trk_sig(void)                /* the instrument, on the pages that show it */
{
    return ui.page >= P_PATTERN && ui.page <= P_TONE ? hash(hash(2166136261u, (uint32_t)sel_trk()), app.lead) : 0u;
}
static uint32_t sp_knob_sig(const knob_t *k)
{
    return k->name ? sp_hash_s(sp_hash_s(2166136261u, k->name), k->val) : 0u;
}
static uint32_t sp_row_sig(void)
{
    if (!sp_list())
        return 0;
    return sp_hash_s(sp_hash_s(hash(2166136261u, lst.sel | (uint32_t)ui.name_cur << 8), lst.row[lst.sel].name),
                     lst.row[lst.sel].val);
}
static void sp_snap(void)
{
    knob_t k[4];
    page_knobs(k);
    for (int i = 0; i < 4; i++)
        sp.kh[i] = sp_knob_sig(&k[i]);
    if (lst.open)
        list_build();
    sp.lh = sp_row_sig();
    sp.lsel = lst.sel;
    sp.page = sp_page_sig();
    sp.trk = sp_trk_sig();
    sp.tempo = (int16_t)csong()->tempo;
}

/* the knobs whose value changed since the last frame, into sp_buf ("Bar 2, Root A"): those a recent input (or the
 * knob's own turn) changed; what changed by itself while playing is not news. 1: something to say */
static int sp_knobs_changed(int input)
{
    knob_t k[4];
    uint32_t now = plat_ms();
    int any = 0;
    page_knobs(k);
    sp_n = 0;
    sp_buf[0] = 0;
    for (int i = 0; i < 4; i++) {
        uint32_t h = sp_knob_sig(&k[i]);
        if (h == sp.kh[i])
            continue;
        sp.kh[i] = h;
        if (!k[i].name || !(input || (ui.touched == i && (int32_t)(ui.touch_until - now) > 0)))
            continue;
        if (any++)
            sp_cat(", ");
        sp_knob(ui.page, i, &k[i]);
    }
    return any;
}
static void speak(void)
{
    uint32_t now = plat_ms(), pg, tr;
    int where = ann_where(), said = sp_said, input = now - sp_in_t < SP_IN_MS;
    sp_said = 0;
    if (!ann_on()) {
        sp.started = 0;
        sp.step = 0;
        return;
    }
    if (!sp.started || where) {                 /* everything on the screen; then its details and the controls */
        sp.started = 1;
        sp.playing = (int8_t)arr_playing;
        sp_snap();
        sp_front(1);
        ann_say(sp_buf, 0, ANN_NOW);
        sp.step = 1;
        return;
    }
    if (sp.step) {                              /* (a frame apart: the queue sends each whole) */
        if (sp.step == 1)
            sp_details();
        else
            sp_controls();
        sp.step = sp.step == 1 ? 2 : 0;
        if (sp_n)
            ann_say(sp_buf, 0, 0);
    }
    if (arr_playing != sp.playing) {            /* play, stop (after a message the button said: in turn) */
        sp.playing = (int8_t)arr_playing;
        ann_say(arr_playing ? (count_beats() ? "Play, count-in" : "Play") : "Stop", 0, said ? 0 : ANN_NOW);
    }
    pg = sp_page_sig();
    tr = sp_trk_sig();
    if (said) {                                 /* a message said what happened: then the page, if it changed, or the
                                                 * knobs the input changed ("EDITING A COPY", then "Low F sharp 3") */
        if (pg != sp.page && !ui.ask) {
            sp_front(0);
            ann_later(sp_buf, 0, 200u, now);
        } else if (pg == sp.page && tr == sp.trk && !ui.ask && !ui.card && !home_shown() && !sp_list() && input &&
                   sp_knobs_changed(0))
            ann_later(sp_buf, 0, 120u, now);
        sp_snap();
        return;
    }
    if (pg != sp.page || tr != sp.trk) {        /* a new page, list, card, question: said when it settles (a question,
                                                 * a card: at once) */
        int at_once = (ui.ask || ui.card) && pg != sp.page;
        sp_snap();
        sp_front(0);
        if (at_once)
            ann_say(sp_buf, 0, ANN_NOW);
        else
            ann_later(sp_buf, ANN_NOW, 200u, now);
        sp.step = 0;
        return;
    }
    if (ui.ask || ui.card)
        return;
    if (home_shown()) {                         /* HOME + SELECT: the tempo */
        if (csong()->tempo != sp.tempo) {
            sp.tempo = (int16_t)csong()->tempo;
            sp_n = 0;
            sp_cat("Tempo ");
            sp_int(sp.tempo);
            ann_later(sp_buf, ANN_NOW, 120u, now);
        }
        return;
    }
    sp.tempo = (int16_t)csong()->tempo;
    if (sp_list()) {                            /* a row moved to, or its value changed */
        uint32_t h;
        list_build();
        h = sp_row_sig();
        if (h != sp.lh) {
            sp.lh = h;
            sp.lsel = lst.sel;
            sp_n = 0;
            sp_buf[0] = 0;
            sp_row();
            ann_later(sp_buf, ANN_NOW, 120u, now);
        }
        return;
    }
    if (sp_knobs_changed(input))                /* a knob (or what an encoder, a key changed on the page): "Tempo 121" */
        ann_later(sp_buf, ANN_NOW, 120u, now);
}

#ifdef PLAT_HOST
/* every page, knob value, list row, help card, chord and HOME held as a screen reader gets them (the "speakdump"
 * command): KIND <tab> the text sent (fm1-reader/tools/audit.mjs puts it in words with web/words/ and checks it) */
static void sp_print(const char *kind, const char *t) { printf("%s\t%s\n", kind, t); }
static project_t sd_proj;
static songs_t sd_songs;
static loops_part_t sd_loops;
static void sd_keep(int back)
{
    static uint8_t keep_app[sizeof app], keep_ui[sizeof ui], keep_lst[sizeof lst];
    if (!back) {
        sd_proj = proj, sd_songs = songs, sd_loops = sloops;
        memcpy(keep_app, &app, sizeof app);
        memcpy(keep_ui, &ui, sizeof ui);
        memcpy(keep_lst, &lst, sizeof lst);
    } else {
        proj = sd_proj, songs = sd_songs, sloops = sd_loops;
        memcpy(&app, keep_app, sizeof app);
        memcpy(&ui, keep_ui, sizeof ui);
        memcpy(&lst, keep_lst, sizeof lst);
    }
}
static void sd_pages(void)                      /* each page: SCREEN, WHERE, its knobs turned both ways, its list */
{
    for (int p = 0; p < NPAGES; p++) {
        knob_t k[4];
        if (p == P_SONG3)
            continue;                           /* (no longer shown) */
        ui.page = (uint8_t)p;
        lst.open = 0;
        sp_front(0);
        sp_print("SCREEN", sp_buf);
        sp_front(1);
        sp_print("WHERE", sp_buf);
        sp_details();
        if (sp_n)
            sp_print("WHERE", sp_buf);
        sp_controls();
        if (sp_n)
            sp_print("WHERE", sp_buf);
        for (int i = 0; i < 4; i++)
            for (int d = -1; d <= 1; d += 2) {
                char last[ANN_MAX + 1] = "";
                sd_keep(0);
                for (int n = 0; n < 140; n++) {
                    page_knobs(k);
                    if (!k[i].name)
                        break;
                    sp_n = 0;
                    sp_knob(p, i, &k[i]);
                    if (!same(sp_buf, last)) {
                        sp_print("KNOB", sp_buf);
                        cat_s(last, sp_buf);
                    } else if (n > 2)
                        break;
                    accel_off = 1;
                    knob(i, d);
                    edits_flush();
                }
                sd_keep(1);
            }
        list_open();
        for (int r = 0; lst.open && r < lst.n; r++) {
            if (lst.row[r].kind == LK_MORE)
                continue;
            lst.sel = (uint8_t)r;
            sp_front(0);
            sp_print("ROW", sp_buf);
            if (lst.row[r].kind == LK_PICK) {   /* its choices */
                sd_keep(0);
                for (int n = 0; n < 18; n++) {
                    list_change(1);
                    list_build();
                    sp_n = 0;
                    sp_row();
                    sp_print("ROW", sp_buf);
                }
                sd_keep(1);
            }
        }
        lst.open = 0;
        for (int b = 0; b < NB; b++) {          /* the help cards (a melody's too) */
            uint8_t lead = app.lead;
            for (int ld = 0; ld <= 1; ld++) {
                app.lead = (uint8_t)ld;
                ui.card = (uint8_t)(b + 1);
                sp_front(0);
                sp_print("HELP", sp_buf);
            }
            app.lead = lead;
        }
        ui.card = 0;
    }
}
static void speak_dump(void)
{
    ui.touched = -1;
    sd_pages();
    app.lead = 1;                               /* the melody's pages */
    sd_pages();
    app.lead = 0;
    lst.open = 0;
    ui.page = P_SETUP;                          /* the battery, each level (WHERE's state) */
    for (int b = -1; b <= 4; b++) {
        batt_host = (int8_t)b;
        sp_front(1);
        sp_print("WHERE", sp_buf);
    }
    batt_host = -2;
    ui.page = P_HOME;                           /* HOME held */
    ui.btn |= 1u << B_HOME;
    ui.btn_t[B_HOME] = plat_ms() - 1000u;
    sp_front(1);
    sp_print("SCREEN", sp_buf);
    sp_details();
    sp_print("WHERE", sp_buf);
    ui.btn &= ~(1u << B_HOME);
    lst.slots = 1;                              /* MEMORY */
    lst.open = 1;
    slots_scan();
    list_build();
    for (int r = 0; r < lst.n; r++) {
        lst.sel = (uint8_t)r;
        sp_front(0);
        sp_print("ROW", sp_buf);
    }
    lst.open = lst.slots = 0;
    for (int r = 0; r < 12; r++)                /* every chord */
        for (int t = 0; t < CH_NTYPES; t++) {
            chord_t c = {(uint8_t)r, (uint8_t)t, (uint8_t)(t == CH_MIN7 ? (r + 5) % 12 : CH_NOBASS)};
            sp_n = 0;
            sp_chord(c);
            sp_print("CHORD", sp_buf);
        }
    {   /* questions and messages the scenarios may not reach, and main_fm1.c's (not in the simulator) */
        static const char *const Q[] = {"ERASE ALL SONGS AND MEMORY?", "PLAY THIS BASS AS WRITTEN?", "CLEAR P3?",
                                        "KEEP YOUR 2 EDITED GROOVES?"};
        static const char *const MSG[][2] = {{"UPDATE MODE IN", "3.."}, {"UPDATE MODE", "CANCELLED"},
                                             {"RESTORE FROM USB", "RESTORED"}, {"RESTORE FROM USB", "NOT RESTORED"},
                                             {"STOP FIRST", "then restore"}, {"QY70 STYLES", "NOT WRITTEN"}};
        for (uint32_t i = 0; i < sizeof Q / sizeof Q[0]; i++) {
            cat_s(ui.ask_q, Q[i]);
            ui.ask = 1;
            ui.ask_foot = i == 3 ? "SEL keep|HOME use Pop's" : 0;
            sp_front(0);
            sp_print("ASK", sp_buf);
        }
        ui.ask = 0;
        ui.ask_foot = 0;
        for (uint32_t i = 0; i < sizeof MSG / sizeof MSG[0]; i++) {
            char t[64];
            uint32_t n = 0;
            for (const char *s = MSG[i][0]; *s; s++)
                t[n++] = *s;
            t[n++] = ' ';
            for (const char *s = MSG[i][1]; *s; s++)
                t[n++] = *s;
            while (t[n - 1] == '.')
                n--;
            t[n] = 0;
            sp_n = 0;
            sp_text(t);
            sp_print("MSG", sp_buf);
        }
    }
}
#endif

void ui_init(void)
{
    memset(&ui, 0, sizeof ui);
    ui.marks_sent = ~0u;                         /* (no sections marked: the engine told so at the first frame) */
    ui.touched = -1;
    ui.centry = -1;
    ui.loop_seen = -1;
    ui.act_t = plat_ms();
    bt_ui_init();
    lcd_fill(0, 0, 240, 240, K_BG);
}

/* the click (Setup's CLICK) to the engine with the app's REC (writing chords, a take, REC on SONG: the engine knows its
 * own recording), and a free take's count-in (the beats before its downbeat click even with CLICK off) */
static void click_poll(void)
{
    int rec = ui.rec_want || ui.rec_chords || ui.take || ui.song_rec;
    uint8_t m = (uint8_t)(1u + (proj.click % 3u) * 2u + (rec != 0));
    uint32_t cin = ui.take == 2 ? ui.take_b0 : 0;
    if (m != ui.click_sent) {
        ui.click_sent = m;
        arr_click(proj.click % 3u, rec);
    }
    if (cin != ui.count_sent) {
        ui.count_sent = cin;
        arr_count_in(cin);
    }
}

#define SONG_WAIT_MS 2000u
void ui_frame(void)
{
    input();
    watch_takes();
    if (ui.rec_want) {                           /* the engine ends a take at a section change: say so */
        if (arr_recording)
            ui.rec_seen = 1;
        else if (ui.rec_seen) {
            ui.rec_want = ui.rec_seen = 0;
            say("RECORD OFF", "new section");
        }
    }
    ui.stopped = arr_playing ? 0 : ui.stopped < 255u ? ui.stopped + 1u : 255u;
    if (ui.stopped == 1u && app.lead && (arr_recording || ui.rec_want)) {
        arr_record(sel_trk(), 0);                /* a lead's REC: off with the song (a stop, its end) */
        ui.rec_want = ui.rec_seen = 0;
        say("RECORD OFF", "SONG STOPPED");
    }
    if (ui.stopped == 1u && arr_ended && app.mode == ARR_SONG) {
        app.row = 0;                             /* the song ended by itself: SONG's cursor back on row 1 (PLAY there: */
        ui.row_follow = 1;                       /* the song again); a stop by PLAY leaves it where it stopped */
    }
    if (!arr_playing || (int32_t)(arr_beats - ui.mode_at) >= 0)
        ui.mode_wait = 0;                        /* the bar line passed (or stopped: PLAY starts it) */
    if (app.mode == ARR_SONG && !csong()->nrows && !ui.song_rec) {
        mode_set(ARR_FREE);                      /* the song emptied (CLEAR SECTIONS, NEW SONG, its last deleted, undo, */
        say("NO SECTIONS", "following you");             /* another song): a song with nothing to play is Free (REC on Song */
    }                                            /* writing its first sections: still the song) */
    yours_poll();
    bt_poll();                                   /* (Bluetooth: the device list's look, what changed said) */
    easy_poll(0);
    preview_poll();                              /* (Sound's preview: a sound just picked) */
    rec_follow_keys();
    leads_poll();
    ne_tick();                                   /* (Notes: EDIT held while recording erases) */
    if (!arr_recording && !ui.rec_want)
        ui.follow_hint = 0;                      /* (REC off: the hint goes) */
    if (ui.song_rec && !song_page()) {           /* REC on SONG writes from SONG: leaving it ends it */
        ui.song_rec = 0;
        say("REC OFF", 0);
    }
    if (arr_playing && ui.row_follow && app.mode == ARR_SONG && arr_mode == ARR_SONG && arr_loop_now >= 0 &&
        arr_row < csong()->nrows)
        app.row = arr_row;                       /* SONG's cursor follows the row playing (until ROW turns) */
    take_poll();
    {   /* app.loop follows the loop playing as it changes (a loop or a song's row): LOOP shows what you hear; a loop
         * picked and waiting for the bar line stays picked (no change seen yet) */
        int ln = arr_loop_now;
        if (ln != ui.loop_seen) {
            ui.loop_seen = (int8_t)ln;
            if (ln >= 0 && ln < ARR_LOOPS && app.mode != ARR_FREE)
                app_loop_set(ln);
        }
        if (arr_playing && ln >= 0)
            app.played = 1;                      /* a loop or a song gave the chord */
    }
    if (app.edit_pend && plat_ms() - app.edit_t >= EDIT_MS)
        edits_flush();
    marks_poll();
    /* a song picked while playing: now, stopped for a frame (not a PLAY the engine has yet to see) and the
     * voices ended (a save pauses the audio) */
    if (!app.song_pend || ui.stopped <= 1u)
        ui.wait_t = plat_ms();
    else if (!gm_voices || plat_ms() - ui.wait_t > SONG_WAIT_MS) {   /* (a long tail: 2 s at most) */
        int s = app.song_pend - 1;
        app.song_pend = 0;
        ui.ask = 0;                              /* (a question was about the song before) */
        song_change(s);
    }
    click_poll();
    keep_poll();                                 /* (before the autosave: hidden chords are never in a loop) */
    undo_tick();
    autosave();
    flash_watch();                               /* (what changed this frame: lit where it landed) */
    draw_header();
    draw_page();
    if (!(lst.open && !ui.card && !home_shown())) {   /* (a list covers the tag, the knobs and the encoders' line) */
        draw_tag();
        draw_knobs();
    }
    draw_footer();                               /* (the encoders' line and the footer: one band) */
    leds();
    speak();                                     /* the screen reader: what changed (announce.c) */
    ann_tick(plat_ms());
    ui.frame++;
}

void ui_input_only(void) { input(); }
