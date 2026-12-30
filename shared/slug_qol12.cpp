/* 1, 2 and X: Pause when you switch away, Autosave, Rapid fire, Mute in the background and Controller rumble
 * (slug_qol.h). The choices are the launcher's, in the game's settings.ini beside SLUG_SETTINGS, as the shaders' are.
 */
#include "slug_qol12.h"
#include "slug_env.h"
#include "slug_capture12.h"
#include "slug_qol_menu.h"
#include "slug_qol.h"
#include "slug_qol_watch.h"
#include "slug_sound.h"
#include "menu.h"
#include "settings.h"
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

extern "C" uint8_t *bus_wram(void);
extern "C" int ng_screen_w;
extern "C" const char *ng_slot_file(void);
extern "C" int slug_train_option_get(const char *name);
extern "C" void new60(void);
extern "C" void stand60(void);
extern "C" int slug_train_replaying(void);
extern "C" void slug_attack_rapid(void); /* A run notes that it was on */
extern "C" int slug_attack_on(void);     /* Score attack: no autosave in a run */

extern "C" int lag_on(void); /* slug_lag12.cpp's */
extern "C" void lag_options_off(void);

namespace {
#ifdef SLUG_TEST
FILE *Log() { /* tests only */
    static FILE *f = getenv("SLUG_QOL_LOG") ? fopen(getenv("SLUG_QOL_LOG"), "w") : nullptr;
    return f;
}

/* SLUG_QOL_RAM=from-to:file: all of work RAM after each of those frames, then the sound commands of the frame (their
 * count and 15 bytes) */
uint8_t sent[16];

void Ram(long frame) {
    static long from = -1, to = -1;
    static FILE *f = nullptr;
    static bool once = false;
    if (const char *e = once ? nullptr : getenv("SLUG_QOL_RAM")) {
        sscanf(e, "%ld-%ld", &from, &to);
        f = fopen(strchr(e, ':') + 1, "wb");
    }
    once = true;
    if (f && frame >= from && frame <= to) {
        fwrite(bus_wram(), 1, 65536, f);
        fwrite(sent, 1, 16, f);
        fflush(f);
    }
    memset(sent, 0, sizeof sent);
}
#endif
long frames = 0;

struct Options {
    std::vector<recomp::FeatureInfo> list;
    std::vector<int> values;
    std::filesystem::path path;

    Options() {
#define X(key, tab, title, words, ...)                                                                                 \
    list.push_back({#key, tab, title, words " Changes right away.", 0, {__VA_ARGS__}});
        SLUG_QOL(X)
#undef X
        list.push_back({"soft_edges", "Display", "Soft edges",
                        "Smooth individual sprite edges, keeping the HUD sharp. Changes right away.", 0, {"Off", "On"}});
        const auto *own = SLUG_ENV("SLUG_FEATURES"), *player = SLUG_ENV("SLUG_SETTINGS");
        path = own && *own      ? std::filesystem::path(own)
            : player && *player ? std::filesystem::absolute(player).parent_path() / "settings.ini"
                                : std::filesystem::path();
        values.assign(list.size(), 0);
        if (!path.empty()) {
            recomp::Ini ini(path);
            ini.load();
            if (SlugOldChoices(ini)) {
                ini.save();
            }
            values = recomp::FeatureValues(ini, list);
        }
        if (values[SLUG_QOL_fps60] && lag_on()) values[SLUG_QOL_fps60] = 0; // Both on in the file: slug_either.h
        if (slug_fps60) slug_fps60(values[SLUG_QOL_fps60]);
    }

    void Set(size_t at, int value) {
        if (at == SLUG_QOL_fps60 && value) lag_options_off();
        if (at == SLUG_QOL_COUNT && values[at] != value) {
            // Interpolated and held frames must not retain the old visual mode.
            new60();
            stand60();
        }
        values[at] = value;
        if (at == SLUG_QOL_fps60 && slug_fps60) slug_fps60(value);
        if (!path.empty()) {
            recomp::Ini ini(path);
            ini.load();
            recomp::SetFeature(ini, list, at, value);
            ini.save();
        }
    }
};

Options &Mine() {
    static Options options;
    return options;
}

int Value(int which) { return Mine().values[static_cast<size_t>(which)]; }

const slugqol::Facts &Game() {
    static const slugqol::Facts &facts = []() -> const slugqol::Facts & {
        const std::string name = std::filesystem::path(ng_slot_file()).filename().string();
        return slugqol::FactsOf(name.rfind("mslugx", 0) == 0 ? 'X' : name.rfind("mslug2", 0) == 0 ? '2' : '1');
    }();
    return facts;
}

/* ---- Autosave: the game's state is taken in one go; the file is written beside the game, which goes on meanwhile ----
 */
std::thread writer;
FILE *ready; /* The next save's file, opened */

void Finish() {
    if (writer.joinable()) {
        writer.join();
    }
}

void Done() { /* The game is closed: a file opened for a save that never came is taken away */
    Finish();
    if (ready) {
        fclose(ready);
        std::error_code error;
        std::filesystem::remove(std::string(qol_state_file()) + ".new", error);
    }
}

void Write(FILE *file, std::string path, std::vector<uint32_t> picture, int width, int mission) {
    const std::string fresh = path + ".new";
    const bool whole = fclose(file) == 0;
    std::error_code error;
    if (!whole) {
        std::filesystem::remove(fresh, error);
        return;
    }
    std::filesystem::rename(fresh, path, error);
    if (error) {
        std::filesystem::remove(fresh, error);
        return;
    }
    /* What the launcher's Saves page shows: as slots.inc's ng_slot_note */
    if (FILE *i = fopen((path + ".info").c_str(), "wb")) {
        fprintf(i, "when=%lld\nwhere=Mission %d\n", static_cast<long long>(time(nullptr)), mission);
        fclose(i);
    }
    const int w = width / 2, h = 112;
    std::vector<uint8_t> t = {'R', 'C', 'T', 'H', 'U', 'M', 'B', '1', static_cast<uint8_t>(w),
        static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(h), 0};
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            for (int shift = 16; shift >= 0; shift -= 8) {
                unsigned sum = 0;
                for (int k = 0; k < 4; k++) {
                    sum += picture[static_cast<size_t>((2 * y + (k >> 1)) * width + 2 * x + (k & 1))] >> shift & 255;
                }
                t.push_back(static_cast<uint8_t>(sum / 4));
            }
        }
    }
    if (FILE *p = fopen((path + ".thumb").c_str(), "wb")) {
        fwrite(t.data(), 1, t.size(), p);
        fclose(p);
    }
}

/* The file is opened beside the game too, as the mission begins: a disk or a virus scanner may take its time over it */
void Open(std::string path) {
    ready = fopen((path + ".new").c_str(), "wb");
    if (ready) {
        setvbuf(ready, nullptr, _IOFBF, 4 << 20); /* All of it stays in memory until the writer closes the file */
    }
}

bool Autosaves() { /* Only a game the launcher started: its saves have a folder */
    if (cap12_plays()) {
        return false; /* A run being played is not the player's own game */
    }
    if (slug_attack_on()) {
        return false;
    }
#ifdef SLUG_TEST
    if (getenv("SLUG_QOL_SAVE")) {
        return Value(SLUG_QOL_autosave) == 0;
    }
#endif
    static const bool launched = getenv("SLUG_NOW") != nullptr;
    return launched && Value(SLUG_QOL_autosave) == 0;
}

void Ready() {
    static bool said = false;
    if (!said) {
        said = true;
        atexit(Done);
    }
    Finish();
    if (!ready) {
        writer = std::thread(Open, std::string(qol_state_file()));
    }
}

void Autosave(const uint32_t *fb, int mission) {
    Finish();
    const std::string path = qol_state_file();
    if (!ready) {
        Open(path);
    }
    FILE *file = ready;
    ready = nullptr;
    if (!file) {
        return;
    }
    if (qol_state_write(file)) {
        fclose(file);
        std::error_code error;
        std::filesystem::remove(path + ".new", error);
        return;
    }
    writer = std::thread(Write, file, path, std::vector<uint32_t>(fb, fb + static_cast<size_t>(ng_screen_w) * 224),
        ng_screen_w, mission);
}

slugqol::RapidFire rapid;
slugqol::MissionBegins begins;
slugqol::Moments moments;
slugqol::Rumble rumble;

bool Watched() {
    return slug_train_replaying() != 0 || cap12_plays();
} /* What was played before, not the player playing */

uint64_t Now() {
#ifdef SLUG_TEST
    static const bool byFrames = getenv("SLUG_QOL_CLOCK") != nullptr; /* A check's clock: the frames */
    if (byFrames) {
        return static_cast<uint64_t>(frames) * 16896000;
    }
#endif
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

void Tell(int player, int strength) {
#ifdef SLUG_TEST
    if (Log()) {
        fprintf(Log(), "%ld %.1f pad %d %d\n", frames, static_cast<double>(Now() % 1000000000000ull) / 1e6, player + 1,
            strength);
        fflush(Log());
    }
#endif
    qol_shake(player, strength);
}
} // namespace

#ifdef SLUG_QOL_SOUND
extern "C" void __real_audio_command(uint8_t);

extern "C" void __wrap_audio_command(uint8_t command) {
    if (sent[0] < 15) {
        sent[++sent[0]] = command;
    }
    __real_audio_command(command);
}
#endif
extern "C" {
int slug_rapid_on(void) { return Value(SLUG_QOL_rapid_fire); } /* slug_lag12.cpp's */

void qol_input(ng_input_t *in) {
    if (rumble.On()) {
        if (qol_behind()) {
            rumble.Stop(Tell);
        } else {
            rumble.Tick(Now(), Tell);
        }
    }
    if (!Value(SLUG_QOL_rapid_fire)) {
        return;
    }
    slug_attack_rapid();
    const uint8_t *ram = bus_wram();
    const bool fix = slug_train_option_get("vulcan_fix") != 0;
    in->p1 = static_cast<uint8_t>(
        rapid.Step(0, in->p1, NG_A, slugqol::Repeats(Game(), ram, 0, fix), static_cast<uint64_t>(frames)));
    in->p2 = static_cast<uint8_t>(
        rapid.Step(1, in->p2, NG_A, slugqol::Repeats(Game(), ram, 1, fix), static_cast<uint64_t>(frames)));
}

static slugqol::Moments momentsBefore; /* As before the frame: it may be run again, slug_lag12.cpp's Early frame */

void qol_before(void) {
#ifdef SLUG_TEST
    if (Log()) {
        moments.Before(Game(), bus_wram());
    }
#endif
    if (Value(SLUG_QOL_rumble)) {
        moments.Before(Game(), bus_wram());
    }
    momentsBefore = moments;
}

void qol_still(void) { rumble.Stop(Tell); }

void qol_after(const uint32_t *fb) {
    const uint8_t *ram = bus_wram();
    frames++;
#ifdef SLUG_TEST
    Ram(frames);
#endif
    const int before = begins.frames, mission = begins.Step(Game(), ram);
    if (begins.frames == 10 && before == 9 && Autosaves()) {
        Ready();
    }
    if (mission && Autosaves()) {
#ifdef SLUG_TEST
        const auto from = std::chrono::steady_clock::now();
#endif
        Autosave(fb, mission);
#ifdef SLUG_TEST
        if (Log()) {
            fprintf(Log(), "%ld autosave mission %d, %.3f ms\n", frames, mission,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
        }
#endif
    }
    const bool shakes = Value(SLUG_QOL_rumble) != 0;
#ifdef SLUG_TEST
    if (!shakes && !Log()) {
        return;
    }
#else
    if (!shakes) {
        moments.Lost();
        return;
    }
#endif
    const bool his = !Watched() && !qol_behind();
    moments.Step(Game(), ram, [&](int player, int weapon) {
#ifdef SLUG_TEST
        if (Log()) {
            fprintf(Log(), weapon < 0 ? "%ld hurt player %d\n" : "%ld shot player %d weapon %d\n", frames, player + 1,
                weapon);
        }
#endif
        if (shakes && his) {
            rumble.Start(player, weapon < 0 ? slugqol::kHurt : slugqol::ShotOf(weapon), Now());
        }
    });
    rumble.Tick(Now(), Tell);
}

void qol_amend(void) { /* The frame just run was run again with later controls */
    if (!Value(SLUG_QOL_rumble)) return;
    moments = momentsBefore;
    const bool his = !Watched() && !qol_behind();
    moments.Step(Game(), bus_wram(), [&](int player, int weapon) {
        if (his) rumble.Start(player, weapon < 0 ? slugqol::kHurt : slugqol::ShotOf(weapon), Now());
    });
}

void qol_lost(void) {
    begins.Lost();
    moments.Lost();
    rumble.Stop(Tell);
}

int cap12_filter(void) { return Value(SLUG_QOL_sound_filter); }

int qol_pauses(void) { return getenv("SLUG_NOW") && Value(SLUG_QOL_pause_unfocused) == 0; }

int qol_esc_quits(void) { return SlugEscQuits() || Value(SLUG_QOL_esc_quits) == 1; }

int qol_vsync(void) { return Value(SLUG_QOL_vsync) == 1; }

int qol_mutes(void) { return Value(SLUG_QOL_mute_unfocused) == 1; }

void (*slug_fps60)(int);

extern "C" int qol_soft_edges(void) { return Value(SLUG_QOL_COUNT) == 1; }

int qol_fps60(void) { return slug_fps60 && Value(SLUG_QOL_fps60) == 1; }

void qol_fps60_set(int on) {
    if (slug_fps60 && Value(SLUG_QOL_fps60) != on) Mine().Set(SLUG_QOL_fps60, on);
}

void qol_sound(int16_t *samples, size_t frames, unsigned rate) {
    static slug::SoundFilter filter;
    filter.Apply(samples, frames * 2, Value(SLUG_QOL_sound_filter), rate, 2);
}
}

namespace slug {
void AddQolRows(recomp::MenuConfig &mc) {
    const size_t first = mc.features.size(), count = Mine().list.size();
    for (const recomp::FeatureInfo &feature : Mine().list) {
        mc.features.push_back({feature.name == "fps60" && !slug_fps60 ? "Absent" : feature.category, feature.title,
            feature.description, feature.choices});
    }
    const auto mine = [first, count](size_t i) { return i >= first && i < first + count; };
    mc.value = [=, value = std::move(mc.value)](size_t i) {
        return mine(i) ? Mine().values[i - first] : value ? value(i) : 0;
    };
    mc.setValue = [=, setValue = std::move(mc.setValue)](size_t i, int v) {
        if (mine(i)) {
            Mine().Set(i - first, v);
        } else if (setValue) {
            setValue(i, v);
        }
    };
    mc.defaultValue = [=, defaultValue = std::move(mc.defaultValue)](
                          size_t i) { return mine(i) || !defaultValue ? 0 : defaultValue(i); };
}

void ResetQol() {
    for (size_t i = 0; i < Mine().list.size(); i++) {
        if (Mine().values[i]) {
            Mine().Set(i, 0);
        }
    }
}
} // namespace slug
