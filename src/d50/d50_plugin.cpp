// SPDX-License-Identifier: GPL-3.0-or-later
//
// MPC/open-mpc adapter: the D50_Engine behind the mpc_engine_t C contract.
// The DB is preloaded by D50_Engine; all UI queries below are memory-only,
// so no SQLite or file I/O ever runs under the wrapper's audio lock.
#include <algorithm>
#include <atomic>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <condition_variable>
#include <strings.h>
#include <memory>
#include <new>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <thread>
#include <unordered_map>
#include <vector>

#include "d50/d50_engine.h"
#include "d50/d50_midi_in.h"
#include "d50/d50_rom_decode.h"

#if defined(__has_include)
#if __has_include("../../build/build_stamp.h")
#include "../../build/build_stamp.h"
#endif
#endif
#ifndef D50_BUILD_ID
#define D50_BUILD_ID "000000"
#endif

extern "C" {
#include "engine.h"
}

namespace {

struct KwCategory {
    std::string name;
    std::vector<std::string> terms;
};

struct DbCategory {
    std::string name;
    int count = 0;
};

enum class CcTarget {
    None, Mod, Volume, Balance, Reverb, Chorus, Cutoff, Resonance,
    Attack, Decay, Release, Bass, Treble, Gain, FilterEg,
    Aftertouch, HoldPedal, Sostenuto
};

struct D50_Plugin {
    int instance_id = 0;
    D50_Engine engine;
    int patch = 1;
    int volume = 100;
    int reverb = 100;
    int chorus = 100;
    int tone_balance = 50;
    int reverb_type = 0;
    int chorus_type = 0;
    int chorus_rate = 35;
    int chorus_depth = 50;
    int mod_wheel = 0;
    int pitch_bend = 8192;
    int aftertouch = 100;       // global D-50 Aftertouch slider, 0..100
    int last_channel_at = 0;
    int last_poly_at = 0;
    int last_poly_note = -1;
    int bank_msb = 0;
    int bank_lsb = 0;
    int fade_samples = 12;
    std::array<CcTarget, 128> cc_targets{};
    int bank_sound = 0;
    bool voice_steal = false;   // panel "Voice Steal": same-note retrigger mode
    bool eq_on = false;         // master EQ (post-FX)
    int eq_treble = 50;         // 0..100, 50 = 0 dB (+/-12 dB)
    int eq_bass = 50;           // 0..100, 50 = 0 dB (+/-12 dB)
    int eq_output = 50;         // bipolar: 0=-18 dB, 50=0 dB, 100=+18 dB

    std::string data_dir;
    std::vector<KwCategory> keywords;

    bool db_search = false;
    int db_type = 0;              // 0 all, 1 programs, 2 combis (D-50 has no combis)
    int db_cat = 1;               // 0 favorites, 1 all, 2.. folders; search: keyword index
    int db_cat_page = 0;
    int db_patch_page = 0;
    int db_sel = -1;
    int db_nav_pos = -1;
    int raw_db_nav = 50;
    int last_db_nav = 50;
    bool db_keyboard = false;
    bool db_kw_active = false;
    int display_rev = 0;
    std::string db_query;

    // DB worker: get_param is polled from the audio thread, so the row set and
    // categories are built here, never in a getter. The mutex only guards the
    // published caches and the small UI state; it is never held across a scan.
    mutable std::mutex db_mu;
    std::condition_variable db_cv;
    std::thread db_thread;
    bool db_stop = false;
    int db_req = 0;               // 0 idle, 1 rebuild filter, 2 toggle favorite
    bool db_export = false;       // "Export Favorites" button
    int db_fav_idx = 0;
    bool db_fav_on = false;
    int db_focus_idx = -1;
    std::chrono::steady_clock::time_point state_at{};
    int pending_pc = -1;
    int pending_pc_msb = 0;
    int pending_pc_lsb = 0;
    std::chrono::steady_clock::time_point pending_pc_at{};
    uint8_t pending_note_vel[128] = {};
    std::vector<int> db_rows;     // published indices into database().entries()
    std::vector<DbCategory> db_cats;
    // idx -> position in db_rows. Rebuilt with db_rows so a program-change
    // focus is O(1); it used to be a linear scan under the audio lock.
    std::unordered_map<int, int> db_pos_by_idx;
    bool log_enabled = false;
    FILE* log_file = nullptr;
    bool bank_seq_mode = false;
    int midi_ch = 0;              // 0 = All, 1..16 = external MIDI channel
    D50_MidiQueue ext_midi;
    std::shared_ptr<D50_MidiHub> midi_hub;
    static constexpr int kPageRows = 48;
};

std::mutex g_live_mu;
std::vector<D50_Plugin*> g_live;
std::atomic<int> g_next_instance_id{1};

void live_add(D50_Plugin* p) {
    std::lock_guard<std::mutex> lk(g_live_mu);
    g_live.push_back(p);
}

void live_remove(D50_Plugin* p) {
    std::lock_guard<std::mutex> lk(g_live_mu);
    g_live.erase(std::remove(g_live.begin(), g_live.end(), p), g_live.end());
}

void log_line(D50_Plugin* p, const char* fmt, ...) {
    if (!p || !p->log_file) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    std::fprintf(p->log_file, "[inst %d] %s\n", p->instance_id, line);
    std::fflush(p->log_file);
}

int put_text(const std::string& text, char* buf, int len) {
    if (!buf || len <= 0) return 0;
    const int n = std::min(len - 1, static_cast<int>(text.size()));
    std::memcpy(buf, text.data(), static_cast<size_t>(n));
    buf[n] = 0;
    return n + 1;
}

// The wrapper polls several readouts on the audio thread. Everything they
// return here must stay allocation-free, so integer values and C strings go
// straight into the caller's buffer instead of through std::string.
int put_text_c(const char* text, char* buf, int len) {
    if (!buf || len <= 0) return 0;
    if (!text) text = "";
    const int n = std::min(len - 1, static_cast<int>(std::strlen(text)));
    std::memcpy(buf, text, static_cast<size_t>(n));
    buf[n] = 0;
    return n + 1;
}

int put_int(long long v, char* buf, int len) {
    if (!buf || len <= 0) return 0;
    int n = std::snprintf(buf, static_cast<size_t>(len), "%lld", v);
    if (n < 0) return 0;
    if (n >= len) n = len - 1;
    return n + 1;
}

std::string join_path(const char* root, const char* rel) {
    std::string base = (root && *root) ? root : ".";
    while (base.size() > 1 && base.back() == '/') base.pop_back();
    return base + "/" + rel;
}


bool file_exists(const std::string& path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

void write_pcm_cache(const std::string& path, const std::vector<int16_t>& blob) {
    const auto slash = path.find_last_of('/');
    if (slash != std::string::npos) ::mkdir(path.substr(0, slash).c_str(), 0755);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    (void)std::fwrite(blob.data(), sizeof(int16_t), blob.size(), f);
    std::fclose(f);
}

int to_int(const char* s) {
    return (s && *s) ? std::atoi(s) : 0;
}

bool is_trigger(const char* s) {
    if (!s || !*s) return false;
    return std::strtod(s, nullptr) != 0.0;
}

bool is_on(const char* s) {
    if (!s) return false;
    char* end = nullptr;
    const double v = std::strtod(s, &end);
    if (end != s && end && *end == 0) return v > 0.5;
    return !strcasecmp(s, "on") || !strcasecmp(s, "open") ||
           !strcasecmp(s, "search") || !std::strcmp(s, "1");
}

int parse_midi_channel(const char* s) {
    if (!s || !*s) return 0;
    if (!strncasecmp(s, "all", 3)) return 0;
    char* end = nullptr;
    long v = std::strtol(s, &end, 10);
    if (end == s || v < 0) return 0;
    return static_cast<int>(std::min<long>(v, 16));
}

const char* midi_channel_name(int ch, char* buf, size_t len) {
    if (ch <= 0) return "All";
    std::snprintf(buf, len, "%d", ch);
    return buf;
}

std::string upper_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool contains_ci(const std::string& text, const std::string& needle) {
    return upper_ascii(text).find(upper_ascii(needle)) != std::string::npos;
}

bool wildcard_ci(const std::string& text, const std::string& pattern) {
    const std::string s = upper_ascii(text);
    const std::string p = upper_ascii(pattern);
    size_t si = 0, pi = 0, star = std::string::npos, mark = 0;
    while (si < s.size()) {
        if (pi < p.size() && p[pi] == s[si]) { ++si; ++pi; }
        else if (pi < p.size() && p[pi] == '*') { star = pi++; mark = si; }
        else if (star != std::string::npos) { pi = star + 1; si = ++mark; }
        else return false;
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

const std::vector<D5_Database::Entry>& entries(const D50_Plugin* p) {
    return p->engine.database().entries();
}

struct DbFilter {
    bool search = false;
    bool kw_active = false;
    int type = 0;
    int cat = 1;
    std::string query;
};

std::vector<DbCategory> build_db_categories(const D50_Plugin* p, bool search) {
    std::vector<DbCategory> out;
    const auto& es = entries(p);
    if (search) {
        if (!p->keywords.empty()) {
            for (const KwCategory& k : p->keywords) out.push_back({k.name, 0});
            return out;
        }
        for (const auto& e : es) {
            if (e.kwcat.empty()) continue;
            auto it = std::find_if(out.begin(), out.end(),
                                   [&](const DbCategory& c) { return c.name == e.kwcat; });
            if (it == out.end()) out.push_back({e.kwcat, 1});
            else ++it->count;
        }
        std::sort(out.begin(), out.end(),
                  [](const DbCategory& a, const DbCategory& b) { return a.name < b.name; });
        return out;
    }
    int fav = 0;
    for (const auto& e : es) if (e.favorite) ++fav;
    out.push_back({"** FAVORITES **", fav});
    out.push_back({"** ALL PATCHES **", static_cast<int>(es.size())});
    for (const auto& c : p->engine.database().categories())
        out.push_back({c.name, c.count});
    return out;
}

bool keyword_matches(const KwCategory& kw, const std::string& name) {
    for (const std::string& term : kw.terms)
        if (contains_ci(name, term)) return true;
    return false;
}

struct QueryTerm {
    std::string pattern;
    bool negate = false;
    int group = 0;
};

bool query_matches(const std::string& text, const std::string& query) {
    if (query.empty()) return true;
    if (query[0] == '&') {
        std::string a = upper_ascii(text), b = upper_ascii(query.substr(1));
        a.erase(std::remove_if(a.begin(), a.end(), [](char c) { return c == ' '; }), a.end());
        b.erase(std::remove_if(b.begin(), b.end(), [](char c) { return c == ' '; }), b.end());
        return a == b;
    }
    std::vector<QueryTerm> terms;
    std::string cur;
    bool neg = false;
    int group = 0;
    for (size_t i = 0; i <= query.size(); ++i) {
        const char c = i < query.size() ? query[i] : '\0';
        if (c == '\0' || c == '&' || c == '|' || c == '!') {
            while (!cur.empty() && std::isspace(static_cast<unsigned char>(cur.back()))) cur.pop_back();
            if (!cur.empty()) terms.push_back({cur, neg, group});
            cur.clear();
            neg = c == '!';
            if (c == '|') ++group;
            if (c == '\0') break;
        } else {
            cur += c;
        }
    }
    if (terms.empty()) return true;
    const int last_group = terms.back().group;
    for (int g = 0; g <= last_group; ++g) {
        bool any = false, ok = true;
        for (const QueryTerm& t : terms) {
            if (t.group != g) continue;
            any = true;
            const bool m = t.pattern.find('*') != std::string::npos
                               ? wildcard_ci(text, t.pattern)
                               : contains_ci(text, t.pattern);
            if (t.negate ? m : !m) { ok = false; break; }
        }
        if (any && ok) return true;
    }
    return false;
}

bool db_match(const D50_Plugin* p, const DbFilter& f, const std::vector<DbCategory>& cats,
              const D5_Database::Entry& e) {
    if (f.type == 2) return false;
    if (f.search) {
        if (!f.query.empty()) return query_matches(e.name, f.query);
        if (f.kw_active && !p->keywords.empty()) {
            if (f.cat < 0 || f.cat >= static_cast<int>(p->keywords.size())) return true;
            return keyword_matches(p->keywords[static_cast<size_t>(f.cat)], e.name);
        }
        if (f.kw_active && p->keywords.empty()) {
            if (f.cat >= 0 && f.cat < static_cast<int>(cats.size()))
                return e.kwcat == cats[static_cast<size_t>(f.cat)].name;
        }
        return true;
    }
    if (f.cat == 0) return e.favorite;
    if (f.cat == 1) return true;
    if (f.cat >= 0 && f.cat < static_cast<int>(cats.size()))
        return e.category == cats[static_cast<size_t>(f.cat)].name;
    return true;
}

std::vector<int> build_db_rows(const D50_Plugin* p, const DbFilter& f,
                               const std::vector<DbCategory>& cats) {
    std::vector<int> rows;
    const auto& es = entries(p);
    rows.reserve(es.size());
    for (int i = 0; i < static_cast<int>(es.size()); ++i)
        if (db_match(p, f, cats, es[static_cast<size_t>(i)])) rows.push_back(i);
    if (f.search && !f.query.empty()) {
        std::stable_sort(rows.begin(), rows.end(), [&](int a, int b) {
            const std::string ua = upper_ascii(es[static_cast<size_t>(a)].name);
            const std::string ub = upper_ascii(es[static_cast<size_t>(b)].name);
            return ua == ub ? a < b : ua < ub;
        });
    }
    return rows;
}

DbFilter current_filter_locked(const D50_Plugin* p) {
    DbFilter f;
    f.search = p->db_search;
    f.kw_active = p->db_kw_active;
    f.type = p->db_type;
    f.cat = p->db_cat;
    f.query = p->db_query;
    return f;
}

int db_window_rows_locked(const D50_Plugin* p) {
    return static_cast<int>(p->db_rows.size());
}

void db_clamp_locked(D50_Plugin* p) {
    const int total = static_cast<int>(p->db_rows.size());
    const int pages = std::max(1, (total + D50_Plugin::kPageRows - 1) / D50_Plugin::kPageRows);
    p->db_patch_page = std::clamp(p->db_patch_page, 0, pages - 1);
    if (p->db_sel >= total) p->db_sel = -1;
    if (p->db_nav_pos >= total) p->db_nav_pos = -1;
}

// Built off-lock (it allocates and walks every row); the caller moves the
// result in under db_mu. Keeps program-change focus O(1) instead of scanning
// up to 14k rows on the audio thread.
std::unordered_map<int, int> build_pos_index(const D50_Plugin* p,
                                             const std::vector<int>& rows) {
    std::unordered_map<int, int> out;
    out.reserve(rows.size());
    const auto& es = entries(p);
    for (int pos = 0; pos < static_cast<int>(rows.size()); ++pos) {
        const int row = rows[static_cast<size_t>(pos)];
        if (row >= 0 && row < static_cast<int>(es.size()))
            out.emplace(es[static_cast<size_t>(row)].idx, pos);   // first wins
    }
    return out;
}

void db_request(D50_Plugin* p, int req = 1) {
    std::lock_guard<std::mutex> lk(p->db_mu);
    p->db_req = req;
    p->db_cv.notify_one();
}

void db_focus_patch(D50_Plugin* p, int idx) {
    if (idx <= 0) return;
    bool request = false;
    {
        std::lock_guard<std::mutex> lk(p->db_mu);
        const auto it = p->db_pos_by_idx.find(idx);
        if (it != p->db_pos_by_idx.end()) {
            const int pos = it->second;
            p->db_nav_pos = pos;
            p->db_patch_page = pos / D50_Plugin::kPageRows;
            p->db_sel = pos % D50_Plugin::kPageRows;
            return;
        }
        // The sound is outside the current category/search. Show All Patches
        // and let the worker land on the requested row.
        p->db_search = false;
        p->db_kw_active = false;
        p->db_query.clear();
        p->db_cat = 1;
        p->db_cat_page = 0;
        p->db_patch_page = 0;
        p->db_sel = -1;
        p->db_nav_pos = -1;
        p->db_focus_idx = idx;
        request = true;
    }
    if (request) db_request(p);
}

void set_bank_context(D50_Plugin* p, const D5_Database::Entry& e) {
    p->bank_msb = e.msb;
    p->bank_lsb = e.lsb;
    p->bank_sound = e.pc;
    p->patch = e.idx;
}

// A patch carries its own reverb/chorus settings. Pull them into the plugin's
// parameter mirror (and bump display_rev) so the host knobs move on load.
void sync_patch_panel(D50_Plugin* p) {
    p->volume = p->engine.volume();
    p->reverb = p->engine.reverbBalance();
    p->chorus = p->engine.chorusBalance();
    p->reverb_type = p->engine.reverbType();
    p->chorus_type = p->engine.chorusType();
    p->chorus_rate = p->engine.chorusRate();
    p->chorus_depth = p->engine.chorusDepth();
    p->tone_balance = p->engine.toneBalance();
    ++p->display_rev;
}


void db_show_all_focus(D50_Plugin* p, int idx) {
    {
        std::lock_guard<std::mutex> lk(p->db_mu);
        p->db_search = false;
        p->db_kw_active = false;
        p->db_query.clear();
        p->db_cat = 1;
        p->db_cat_page = 0;
        p->db_patch_page = 0;
        p->db_sel = -1;
        p->db_nav_pos = -1;
        p->db_focus_idx = idx;
    }
    db_request(p);
}

// ---------------------------------------------------------- favorites export
// "Export Favorites": write every favorite as a bank next to Content -- a
// standard D-50 .syx DT1 dump and the Roland plugin's KoaBankFile .bin, both
// named DEE50+FAV_n. Empty slots are a silent INIT program. Runs on the DB
// worker, never on the audio/UI path.
void ensure_dir(const std::string& d) {
#if defined(__linux__) || defined(__APPLE__)
    (void)::mkdir(d.c_str(), 0755);   // exists or unwritable: the fopen decides
#endif
}

void write_file(const std::string& path, const std::string& bytes) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    if (!bytes.empty()) std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
}

const char kD50Chars[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                         "abcdefghijklmnopqrstuvwxyz1234567890-";

void encode_d50_name(uint8_t dst[18], const char* name) {
    std::memset(dst, 0, 18);   // 0 is a space in this alphabet
    if (!name) return;
    for (int i = 0; i < 18 && name[i]; ++i) {
        const char* hit = std::strchr(kD50Chars, name[i]);
        dst[i] = hit ? static_cast<uint8_t>(hit - kD50Chars) : 0;
    }
}

char decode_d50_char(uint8_t v) { return kD50Chars[v & 0x3F]; }

void export_favorites(D50_Plugin* p) {
    std::vector<const D5_Database::Entry*> favs;
    for (const auto& e : entries(p))
        if (e.favorite) favs.push_back(&e);
    if (favs.empty()) return;

    // Fill empty slots with a real, silent INIT program (the DB's IDX 12481);
    // the Roland plugin rejects a bank whose empty slots are all-zero.
    uint8_t init[448] = {};
    if (const D5_Database::Entry* ie = p->engine.database().find(12481))
        std::memcpy(init, ie->bytes.data(), 448);
    else if (!favs.empty())
        std::memcpy(init, favs[0]->bytes.data(), 448);
    encode_d50_name(init + 6 * 64, "INIT");

    const std::string dir = join_path(p->data_dir.c_str(), "Content");
    ensure_dir(dir);

    for (size_t start = 0, bank = 1; start < favs.size(); start += 64, ++bank) {
        const size_t count = std::min<size_t>(64, favs.size() - start);
        std::vector<uint8_t> img(64 * 448);
        for (int slot = 0; slot < 64; ++slot)
            std::memcpy(img.data() + slot * 448, init, 448);
        for (size_t i = 0; i < count; ++i)
            std::memcpy(img.data() + i * 448, favs[start + i]->bytes.data(), 448);

        // .syx: DT1 messages of 256 bytes at 02-00-00 (0x8000), 112 messages.
        std::string syx;
        syx.reserve(img.size() / 256 * 266);
        for (size_t off = 0; off < img.size(); off += 256) {
            const int addr = 0x8000 + static_cast<int>(off);
            const int m5 = (addr / 16384) & 0x7F;
            const int m6 = (addr / 128) & 0x7F;
            const int m7 = addr & 0x7F;
            int total = m5 + m6 + m7;
            for (int k = 0; k < 256; ++k) total += img[off + k];
            const int ck = (128 - total % 128) % 128;
            const uint8_t hdr[8] = {0xF0, 0x41, 0x00, 0x14, 0x12,
                                    static_cast<uint8_t>(m5),
                                    static_cast<uint8_t>(m6),
                                    static_cast<uint8_t>(m7)};
            syx.append(reinterpret_cast<const char*>(hdr), 8);
            syx.append(reinterpret_cast<const char*>(img.data() + off), 256);
            const uint8_t tail[2] = {static_cast<uint8_t>(ck), 0xF7};
            syx.append(reinterpret_cast<const char*>(tail), 2);
        }
        write_file(dir + "/DEE50+FAV_" + std::to_string(bank) + ".syx", syx);

        // .bin: KoaBankFile = 22-byte header + 64 x (20-byte ASCII name + 448).
        // Record order is UP1 UP2 LP1 LP2 UC LC Patch; UC/LC carry 10-byte ASCII
        // tone names and Patch carries the 18-byte ASCII patch name; bytes
        // 44..46 of the patch block are the fixed 03 0f 0d marker.
        std::string bin = "KoaBankFile00003PG-D50";
        for (int slot = 0; slot < 64; ++slot) {
            const uint8_t* prog = img.data() + slot * 448;
            uint8_t koa[448];
            std::memcpy(koa + 0,   prog + 0,   64);   // UP1
            std::memcpy(koa + 64,  prog + 64,  64);   // UP2
            std::memcpy(koa + 128, prog + 192, 64);   // LP1
            std::memcpy(koa + 192, prog + 256, 64);   // LP2
            std::memcpy(koa + 256, prog + 128, 64);   // UC
            std::memcpy(koa + 320, prog + 320, 64);   // LC
            std::memcpy(koa + 384, prog + 384, 64);   // Patch
            for (int k = 0; k < 10; ++k) {
                koa[256 + k] = static_cast<uint8_t>(decode_d50_char(prog[128 + k]));
                koa[320 + k] = static_cast<uint8_t>(decode_d50_char(prog[320 + k]));
            }
            char pname[20];
            std::memset(pname, ' ', 18);
            pname[18] = 0;
            pname[19] = 0;
            for (int k = 0; k < 18; ++k) {
                pname[k] = decode_d50_char(prog[384 + k]);
                koa[384 + k] = static_cast<uint8_t>(pname[k]);
            }
            koa[384 + 44] = 3;
            koa[384 + 45] = 15;
            koa[384 + 46] = 13;
            bin.append(pname, 20);
            bin.append(reinterpret_cast<const char*>(koa), 448);
        }
        write_file(dir + "/DEE50+FAV_" + std::to_string(bank) + ".bin", bin);
    }
}

void db_worker_main(D50_Plugin* p) {
    for (;;) {
        DbFilter f;
        int req = 0, fav_idx = 0;
        bool fav_on = false, do_export = false;
        {
            std::unique_lock<std::mutex> lk(p->db_mu);
            p->db_cv.wait(lk, [&] {
                return p->db_stop || p->db_req != 0 || p->db_export;
            });
            if (p->db_stop) break;
            req = p->db_req;
            p->db_req = 0;
            do_export = p->db_export;
            p->db_export = false;
            f = current_filter_locked(p);
            fav_idx = p->db_fav_idx;
            fav_on = p->db_fav_on;
        }
        if (req == 2) p->engine.database().setFavorite(fav_idx, fav_on);
        if (do_export) export_favorites(p);
        if (req == 0 && !do_export) continue;   // export-only: no view rebuild
        auto cats = build_db_categories(p, f.search);
        auto rows = build_db_rows(p, f, cats);
        auto pos_idx = build_pos_index(p, rows);
        {
            std::lock_guard<std::mutex> lk(p->db_mu);
            p->db_cats = std::move(cats);
            p->db_rows = std::move(rows);
            p->db_pos_by_idx = std::move(pos_idx);
            db_clamp_locked(p);
            if (p->db_focus_idx > 0) {
                const auto it = p->db_pos_by_idx.find(p->db_focus_idx);
                if (it != p->db_pos_by_idx.end()) {
                    const int pos = it->second;
                    p->db_nav_pos = pos;
                    p->db_patch_page = pos / D50_Plugin::kPageRows;
                    p->db_sel = pos % D50_Plugin::kPageRows;
                    p->db_focus_idx = -1;
                }
            }
        }
    }
}

int db_cat_count(const D50_Plugin* p) {
    std::lock_guard<std::mutex> lk(p->db_mu);
    return static_cast<int>(p->db_cats.size());
}


int db_window_rows(const D50_Plugin* p) {
    std::lock_guard<std::mutex> lk(p->db_mu);
    return db_window_rows_locked(p);
}

const D5_Database::Entry* db_row_entry(const D50_Plugin* p, int pos) {
    int row = -1;
    {
        std::lock_guard<std::mutex> lk(p->db_mu);
        if (pos < 0 || pos >= static_cast<int>(p->db_rows.size())) return nullptr;
        row = p->db_rows[static_cast<size_t>(pos)];
    }
    const auto& es = entries(p);
    if (row < 0 || row >= static_cast<int>(es.size())) return nullptr;
    return &es[static_cast<size_t>(row)];
}

const D5_Database::Entry* db_selected_entry(const D50_Plugin* p) {
    int pos = -1;
    {
        std::lock_guard<std::mutex> lk(p->db_mu);
        if (p->db_sel < 0) return nullptr;
        pos = p->db_patch_page * D50_Plugin::kPageRows + p->db_sel;
    }
    return db_row_entry(p, pos);
}

const D5_Database::Entry* db_selected_entry_try(const D50_Plugin* p,
                                                 std::unique_lock<std::mutex>& lk) {
    lk = std::unique_lock<std::mutex>(p->db_mu, std::try_to_lock);
    if (!lk.owns_lock() || p->db_sel < 0) return nullptr;
    const int pos = p->db_patch_page * D50_Plugin::kPageRows + p->db_sel;
    if (pos < 0 || pos >= static_cast<int>(p->db_rows.size())) return nullptr;
    const int row = p->db_rows[static_cast<size_t>(pos)];
    const auto& es = entries(p);
    if (row < 0 || row >= static_cast<int>(es.size())) return nullptr;
    return &es[static_cast<size_t>(row)];
}


void db_select_patch_offset(D50_Plugin* p, int off) {
    int idx = 0, pos = 0;
    {
        std::lock_guard<std::mutex> lk(p->db_mu);
        const int nrows = db_window_rows_locked(p);
        if (off < 0 || off >= nrows) return;
        pos = off;
        const int row = p->db_rows[static_cast<size_t>(pos)];
        const auto& es = entries(p);
        if (row < 0 || row >= static_cast<int>(es.size())) return;
        idx = es[static_cast<size_t>(row)].idx;
    }
    if (!p->engine.selectPatch(idx)) return;
    {
        std::lock_guard<std::mutex> lk(p->db_mu);
        p->db_sel = off % D50_Plugin::kPageRows;
        p->db_patch_page = off / D50_Plugin::kPageRows;
        p->db_nav_pos = pos;
    }
    p->patch = idx;
    const D5_Database::Entry* selected = p->engine.database().find(idx);
    if (selected) {
        p->bank_msb = selected->msb;
        p->bank_lsb = selected->lsb;
        p->bank_sound = selected->pc;
    }
    sync_patch_panel(p);
}

void db_select_category(D50_Plugin* p, int cat) {
    {
        std::lock_guard<std::mutex> lk(p->db_mu);
        const int n = static_cast<int>(p->db_cats.size());
        if (n <= 0) return;
        p->db_cat = std::clamp(cat, 0, n - 1);
        p->db_cat_page = p->db_cat / 16;
        p->db_patch_page = 0;
        p->db_sel = -1;
        p->db_nav_pos = -1;
        if (p->db_search) { p->db_query.clear(); p->db_kw_active = true; }
    }
    db_request(p);
}

void db_step(D50_Plugin* p, int step) {
    int target = -1;
    {
        std::lock_guard<std::mutex> lk(p->db_mu);
        const int total = static_cast<int>(p->db_rows.size());
        if (total <= 0) return;
        // db_sel is the slot inside the page, not the row in the result set.
        // Stepping from it directly made the first row of page 2 jump back to
        // page 1 on the next press.
        int off = p->db_sel >= 0
                      ? p->db_patch_page * D50_Plugin::kPageRows + p->db_sel
                      : p->db_nav_pos;
        if (off < 0 || off >= total)
            off = step > 0 ? 0 : total - 1;
        else {
            off += step;
            if (off < 0) off = total - 1;
            else if (off >= total) off = 0;
        }
        target = off;
    }
    db_select_patch_offset(p, target);
}

// DB-page buttons move whole pages. Patch stepping stays on the separate
// Prev/Next controls and the DB Nav knob.
void db_page_step(D50_Plugin* p, int step) {
    std::lock_guard<std::mutex> lk(p->db_mu);
    const int total = static_cast<int>(p->db_rows.size());
    const int pages = std::max(1, (total + D50_Plugin::kPageRows - 1) /
                                      D50_Plugin::kPageRows);
    if (pages <= 1) return;
    int page = p->db_patch_page + step;
    if (page < 0) page = pages - 1;
    else if (page >= pages) page = 0;
    p->db_patch_page = page;
    ++p->display_rev;
}

void db_nav_step(D50_Plugin* p, int step) {
    int target = -1;
    {
        std::lock_guard<std::mutex> lk(p->db_mu);
        const int total = static_cast<int>(p->db_rows.size());
        if (total <= 0) return;
        int pos;
        if (p->db_nav_pos < 0) pos = step > 0 ? 0 : total - 1;
        else {
            pos = p->db_nav_pos + step;
            if (pos < 0) pos = total - 1;
            else if (pos >= total) pos = 0;
        }
        p->db_nav_pos = pos;
        p->db_patch_page = pos / D50_Plugin::kPageRows;
        p->db_sel = pos % D50_Plugin::kPageRows;
        target = pos;
    }
    db_select_patch_offset(p, target);
}

std::string norm_cc_name(const char* key) {
    std::string out;
    for (const char* q = key; q && *q; ++q) {
        const unsigned char c = static_cast<unsigned char>(*q);
        if (std::isalnum(c))
            out += static_cast<char>(std::tolower(c));
    }
    return out;
}

CcTarget cc_target_for_name(const char* key) {
    const std::string n = norm_cc_name(key);
    if (n == "mod" || n == "modwheel") return CcTarget::Mod;
    if (n == "volume") return CcTarget::Volume;
    if (n == "balance" || n == "pan") return CcTarget::Balance;
    if (n == "reverb") return CcTarget::Reverb;
    if (n == "chorus") return CcTarget::Chorus;
    if (n == "cutoff") return CcTarget::Cutoff;
    if (n == "resonance") return CcTarget::Resonance;
    if (n == "attack") return CcTarget::Attack;
    if (n == "decay") return CcTarget::Decay;
    if (n == "release") return CcTarget::Release;
    if (n == "bass") return CcTarget::Bass;
    if (n == "treble") return CcTarget::Treble;
    if (n == "gain" || n == "output") return CcTarget::Gain;
    if (n == "filtereg" || n == "egint") return CcTarget::FilterEg;
    if (n == "aftertouch" || n == "pressure") return CcTarget::Aftertouch;
    if (n == "hold" || n == "holdpedal" || n == "sustainpedal")
        return CcTarget::HoldPedal;
    if (n == "sostenuto") return CcTarget::Sostenuto;
    return CcTarget::None;
}

void set_cc_target(D50_Plugin* p, CcTarget target, int cc) {
    for (CcTarget& t : p->cc_targets)
        if (t == target) t = CcTarget::None;
    if (cc >= 0 && cc < 128) p->cc_targets[cc] = target;
}

void init_cc_defaults(D50_Plugin* p) {
    p->cc_targets.fill(CcTarget::None);
    set_cc_target(p, CcTarget::Mod, 1);
    set_cc_target(p, CcTarget::Volume, 8);
    set_cc_target(p, CcTarget::Balance, 10);
    set_cc_target(p, CcTarget::Cutoff, 74);
    set_cc_target(p, CcTarget::Resonance, 71);
    set_cc_target(p, CcTarget::Attack, 73);
    set_cc_target(p, CcTarget::Release, 72);
    set_cc_target(p, CcTarget::Decay, 75);
    set_cc_target(p, CcTarget::Reverb, 91);
    set_cc_target(p, CcTarget::Chorus, 93);
    set_cc_target(p, CcTarget::HoldPedal, 64);
    set_cc_target(p, CcTarget::Sostenuto, 66);
    set_cc_target(p, CcTarget::Aftertouch, 4);
}

int parse_cc_value(const char* s) {
    while (s && (*s == ' ' || *s == '\t')) ++s;
    if (!s || !*s) return -1;
    if (!strncasecmp(s, "none", 4) || !strncasecmp(s, "off", 3)) return -2;
    if (!strncasecmp(s, "cc", 2)) {
        s += 2;
        if (*s == '#') ++s;
    }
    char* end = nullptr;
    const long n = std::strtol(s, &end, 10);
    if (end == s || n < 0 || n > 127) return -1;
    return static_cast<int>(n);
}

void load_config(D50_Plugin* p) {
    init_cc_defaults(p);
    const std::string path = join_path(p->data_dir.c_str(), "d50+.conf");
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) {
        f = std::fopen(path.c_str(), "w");
        if (f) {
            std::fputs("# D-50+ configuration\n"
                      "enableLog = 0\n"
                      "bank_seq_mode = 0\n", f);
            std::fclose(f);
        }
        return;
    }
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        // A # begins a comment only at the start or after whitespace, so
        // values such as CC#74 survive.
        for (char* hash = line; (hash = std::strchr(hash, '#')); ) {
            if (hash == line || hash[-1] == ' ' || hash[-1] == '\t') {
                *hash = 0;
                break;
            }
            ++hash;
        }
        char* eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char* k = line;
        char* v = eq + 1;
        while (*k == ' ' || *k == '\t') ++k;
        while (*v == ' ' || *v == '\t') ++v;
        size_t kl = std::strlen(k);
        while (kl && (k[kl - 1] == ' ' || k[kl - 1] == '\t')) k[--kl] = 0;
        size_t vl = std::strlen(v);
        while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) v[--vl] = 0;
        const CcTarget target = cc_target_for_name(k);
        if (target != CcTarget::None) {
            const int cc = parse_cc_value(v);
            if (cc == -2) set_cc_target(p, target, -1);
            else if (cc >= 0) set_cc_target(p, target, cc);
        } else if (!std::strcmp(k, "enableLog")) {
            p->log_enabled = std::atoi(v) != 0;
        } else if (!std::strcmp(k, "bank_seq_mode")) {
            p->bank_seq_mode = std::atoi(v) != 0;
        } else if (!std::strcmp(k, "fade_samples")) {
            p->fade_samples = std::clamp(std::atoi(v), 4, 128);
        }
    }
    std::fclose(f);
}

void db_load_keywords(D50_Plugin* p) {
    p->keywords.clear();
    const char* candidates[] = {p->data_dir.c_str(), "."};
    FILE* f = nullptr;
    std::string path;
    for (const char* dir : candidates) {
        if (!dir || !*dir) continue;
        path = join_path(dir, "keywords.conf");
        f = std::fopen(path.c_str(), "r");
        if (f) break;
    }
    if (!f) return;
    char line[512];
    while (std::fgets(line, sizeof line, f) && p->keywords.size() < 128) {
        char* nl = std::strpbrk(line, "\r\n");
        if (nl) *nl = 0;
        char* hash = std::strchr(line, '#');
        if (hash) *hash = 0;
        char* eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char* name = line;
        char* pat = eq + 1;
        while (*name == ' ' || *name == '\t') ++name;
        size_t nl2 = std::strlen(name);
        while (nl2 && (name[nl2 - 1] == ' ' || name[nl2 - 1] == '\t')) name[--nl2] = 0;
        while (*pat == ' ' || *pat == '\t') ++pat;
        size_t pl = std::strlen(pat);
        while (pl && (pat[pl - 1] == ' ' || pat[pl - 1] == '\t')) pat[--pl] = 0;
        if (!*name || !*pat) continue;
        KwCategory kw;
        kw.name = name;
        std::string terms = pat;
        size_t start = 0;
        while (start <= terms.size()) {
            const size_t bar = terms.find('|', start);
            const size_t end = bar == std::string::npos ? terms.size() : bar;
            std::string t = terms.substr(start, end - start);
            while (!t.empty() && std::isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
            while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
            if (!t.empty()) kw.terms.push_back(lower_ascii(t));
            if (bar == std::string::npos) break;
            start = bar + 1;
        }
        if (!kw.terms.empty()) p->keywords.push_back(std::move(kw));
    }
    std::fclose(f);
}

std::string pct_encode(const std::string& v) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : v) {
        if (std::isalnum(c) || c == '.' || c == '_' || c == '-') o += static_cast<char>(c);
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}

std::string pct_decode(const char* s) {
    std::string o;
    for (const char* q = s; *q; ++q) {
        if (q[0] == '%' && std::isxdigit(static_cast<unsigned char>(q[1])) &&
            std::isxdigit(static_cast<unsigned char>(q[2]))) {
            char h[3] = {q[1], q[2], 0};
            o += static_cast<char>(std::strtol(h, nullptr, 16));
            q += 2;
        } else {
            o += *q;
        }
    }
    return o;
}

std::string hex_encode(const uint8_t* p, size_t n) {
    static const char* hex = "0123456789abcdef";
    std::string o;
    o.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        o += hex[p[i] >> 4];
        o += hex[p[i] & 15];
    }
    return o;
}

int hex_decode(const char* s, uint8_t* out, int max) {
    int n = 0;
    while (s[0] && s[1] && n < max) {
        char h[3] = {s[0], s[1], 0};
        out[n++] = static_cast<uint8_t>(std::strtol(h, nullptr, 16));
        s += 2;
    }
    return n;
}

int state_get(D50_Plugin* p, char* buf, int len) {
    std::string out = "D50S1;name=" + pct_encode(p->engine.patchName());
    out += ";vol=" + std::to_string(p->volume);
    out += ";rev=" + std::to_string(p->reverb);
    out += ";cho=" + std::to_string(p->chorus);
    out += ";tone=" + std::to_string(p->tone_balance);
    out += ";rtype=" + std::to_string(p->reverb_type);
    out += ";ctype=" + std::to_string(p->chorus_type);
    out += ";crate=" + std::to_string(p->chorus_rate);
    out += ";cdepth=" + std::to_string(p->chorus_depth);
    out += ";fx=" + std::string(p->engine.fxEnabled() ? "1" : "0");
    out += ";reset=" + std::string(p->engine.resetLoad() ? "1" : "0");
    out += ";vm=" + std::string(p->voice_steal ? "1" : "0");
    out += ";mch=" + std::to_string(p->midi_ch);
    out += ";lim=" + std::string(p->engine.limiterEnabled() ? "1" : "0");
    out += ";eqon=" + std::string(p->eq_on ? "1" : "0");
    out += ";eqt=" + std::to_string(p->eq_treble);
    out += ";eqb=" + std::to_string(p->eq_bass);
    out += ";eqo=" + std::to_string(p->eq_output);
    out += ";mod=" + std::to_string(p->engine.modWheel());
    out += ";at=" + std::to_string(p->aftertouch);
    out += ";mac=";
    for (int i = 0; i < D50_Engine::kMacCount; ++i) {
        if (i) out += ',';
        out += std::to_string(p->engine.macro(i));
    }
    out += ";raw=" + hex_encode(p->engine.rawPatch().data(), p->engine.rawPatch().size());
    return put_text(out, buf, len);
}

void state_set(D50_Plugin* p, const char* state) {
    if (!state || std::strncmp(state, "D50S1;", 6)) return;
    std::string copy = state;
    int idx = -1;
    int volume = p->volume, reverb = p->reverb, chorus = p->chorus;
    int tone = p->tone_balance, rtype = p->reverb_type, ctype = p->chorus_type;
    int crate = p->chorus_rate, cdepth = p->chorus_depth;
    bool fx = p->engine.fxEnabled(), reset = p->engine.resetLoad();
    bool vm = p->voice_steal;
    int midi_ch = p->midi_ch;
    bool lim = p->engine.limiterEnabled();
    bool eqon = p->eq_on;
    int eqt = p->eq_treble, eqb = p->eq_bass, eqo = p->eq_output;
    int mod = p->engine.modWheel();
    int aftertouch = p->aftertouch;
    int mac[D50_Engine::kMacCount];
    bool have_mac = false;
    for (int i = 0; i < D50_Engine::kMacCount; ++i) mac[i] = p->engine.macro(i);
    uint8_t raw[448] = {};
    int raw_len = 0;
    std::string name;
    char* save = nullptr;
    for (char* tok = strtok_r(copy.data() + 6, ";", &save); tok;
         tok = strtok_r(nullptr, ";", &save)) {
        char* eq = std::strchr(tok, '=');
        if (!eq) continue;
        *eq = 0;
        const char* k = tok;
        char* v = eq + 1;
        if (!std::strcmp(k, "name")) name = pct_decode(v);
        else if (!std::strcmp(k, "vol")) volume = std::atoi(v);
        else if (!std::strcmp(k, "rev")) reverb = std::atoi(v);
        else if (!std::strcmp(k, "cho")) chorus = std::atoi(v);
        else if (!std::strcmp(k, "tone")) tone = std::atoi(v);
        else if (!std::strcmp(k, "rtype")) rtype = std::atoi(v);
        else if (!std::strcmp(k, "ctype")) ctype = std::atoi(v);
        else if (!std::strcmp(k, "crate")) crate = std::atoi(v);
        else if (!std::strcmp(k, "cdepth")) cdepth = std::atoi(v);
        else if (!std::strcmp(k, "fx")) fx = std::atoi(v) != 0;
        else if (!std::strcmp(k, "reset")) reset = std::atoi(v) != 0;
        else if (!std::strcmp(k, "vm")) vm = std::atoi(v) != 0;
        else if (!std::strcmp(k, "mch")) midi_ch = std::atoi(v);
        else if (!std::strcmp(k, "lim")) lim = std::atoi(v) != 0;
        else if (!std::strcmp(k, "eqon")) eqon = std::atoi(v) != 0;
        else if (!std::strcmp(k, "eqt")) eqt = std::atoi(v);
        else if (!std::strcmp(k, "eqb")) eqb = std::atoi(v);
        else if (!std::strcmp(k, "eqo")) eqo = std::atoi(v);
        else if (!std::strcmp(k, "mod")) mod = std::atoi(v);
        else if (!std::strcmp(k, "at")) aftertouch = std::atoi(v);
        else if (!std::strcmp(k, "mac")) {
            int i = 0;
            for (const char* q = v; i < D50_Engine::kMacCount && *q;) {
                mac[i++] = std::atoi(q);
                const char* comma = std::strchr(q, ',');
                if (!comma) break;
                q = comma + 1;
            }
            have_mac = i == D50_Engine::kMacCount;
        } else if (!std::strcmp(k, "raw")) {
            raw_len = hex_decode(v, raw, sizeof raw);
        }
    }
    if (have_mac) {
        for (int i = 0; i < D50_Engine::kMacCount; ++i)
            p->engine.setMacro(i, mac[i]);
    }
    p->volume = std::clamp(volume, 0, 100);
    p->reverb = std::clamp(reverb, 0, 100);
    p->chorus = std::clamp(chorus, 0, 100);
    p->tone_balance = std::clamp(tone, 0, 100);
    p->reverb_type = std::clamp(rtype, 0, 31);
    p->chorus_type = std::clamp(ctype, 0, 7);
    p->chorus_rate = std::clamp(crate, 0, 100);
    p->chorus_depth = std::clamp(cdepth, 0, 100);
    p->engine.setFxEnabled(fx);
    p->engine.setResetLoad(reset);
    p->voice_steal = vm;
    p->engine.setSameNoteReuse(vm);
    p->midi_ch = std::clamp(midi_ch, 0, 16);
    p->ext_midi.set_channel(p->midi_ch);
    {
        char nb[8];
        log_line(p, "State restore: MIDI Ch=%s", midi_channel_name(p->midi_ch, nb, sizeof nb));
    }
    p->engine.setLimiterEnabled(lim);
    p->eq_on = eqon;
    p->eq_treble = std::clamp(eqt, 0, 100);
    p->eq_bass = std::clamp(eqb, 0, 100);
    p->eq_output = std::clamp(eqo, 0, 100);
    p->engine.setEqEnabled(p->eq_on);
    p->engine.setEqTreble(p->eq_treble);
    p->engine.setEqBass(p->eq_bass);
    p->engine.setEqOutput(p->eq_output);
    p->engine.setModWheel(std::clamp(mod, 0, 127));
    p->mod_wheel = std::clamp(mod, 0, 127);
    p->aftertouch = std::clamp(aftertouch, 0, 100);
    p->engine.setAftertouchAmount(p->aftertouch * 0.01f);
    if (raw_len == 448) {
        // The snapshot is authoritative. Only use an index if this exact
        // patch still exists in the current DB, for list selection/arrows.
        idx = p->engine.database().findPatchBytes(raw);
        p->engine.loadRawPatch(raw, name.c_str(), idx);
        p->patch = idx > 0 ? idx : 0;
        if (idx > 0) {
            const D5_Database::Entry* e = p->engine.database().find(idx);
            if (e) set_bank_context(p, *e);
        }
    } else if (idx > 0) {
        if (p->engine.selectPatch(idx)) p->patch = idx;
    }
    p->engine.setVolume(p->volume);
    p->engine.setReverb(p->reverb);
    p->engine.setChorus(p->chorus);
    p->engine.setToneBalance(p->tone_balance);
    p->engine.setReverbType(p->reverb_type);
    p->engine.setChorusType(p->chorus_type);
    p->engine.setChorusRate(p->chorus_rate);
    p->engine.setChorusDepth(p->chorus_depth);
    ++p->display_rev;
    p->state_at = std::chrono::steady_clock::now();
    // A loaded preset starts in the default browsing recordset: All Patches.
    db_show_all_focus(p, p->patch > 0 ? p->patch : 0);
}

void* create(const char* data_dir) {
    const std::string pcm = join_path(data_dir, "Content/d5gen/d5_pcm.bin");
    const std::string roms = join_path(data_dir, "Content/ROMs");
    const std::string db = join_path(data_dir, "Content/d50+.db");
    D50_Plugin* p = new (std::nothrow) D50_Plugin();
    if (!p) return nullptr;
    p->instance_id = g_next_instance_id.fetch_add(1);
    p->data_dir = data_dir && *data_dir ? data_dir : ".";
    load_config(p);
    bool ready = false;
    if (file_exists(pcm)) ready = p->engine.init(pcm.c_str(), db.c_str(), 44100.0f);
    if (!ready) {
        // No usable blob: build it from the user's own PCM ROMs. The decoded
        // vector stays inside the engine; the on-disk copy is a local cache.
        std::vector<int16_t> blob;
        std::string error;
        if (d50::decode_rom_pcm(roms, blob, &error)) {
            write_pcm_cache(pcm, blob);
            ready = p->engine.initFromPcm(std::move(blob), db.c_str(), 44100.0f);
        } else {
            std::fprintf(stderr, "DEE-50+: no PCM data: %s\n", error.c_str());
        }
    }
    if (!ready) {
        delete p;
        return nullptr;
    }
    if (p->log_enabled) {
        const std::string log_path = join_path(p->data_dir.c_str(), "d50+.log");
        p->log_file = std::fopen(log_path.c_str(), "a");
        if (p->log_file) log_line(p, "DEE-50+ log opened");
    }
    p->ext_midi.set_channel(p->midi_ch);
    bool hub_created = false;
    p->midi_hub = D50_MidiHub::acquire(&hub_created);
    if (p->midi_hub) {
        p->midi_hub->add(&p->ext_midi);
        char chbuf[8];
        log_line(p, "External MIDI port Dee-50+ %s (client MockbaMod), %s, channel=%s, attached=%d",
                 p->midi_hub->is_open() ? "ready" : "unavailable",
                 hub_created ? "created" : "joined existing",
                 midi_channel_name(p->midi_ch, chbuf, sizeof chbuf),
                 p->midi_hub->sink_count());
    }
    p->patch = p->engine.patchIndex();
    p->engine.setFadeSamples(p->fade_samples);
    p->engine.setSameNoteReuse(p->voice_steal);   // default: Off (original mode)
    p->engine.setEqEnabled(p->eq_on);
    p->engine.setEqTreble(p->eq_treble);
    p->engine.setEqBass(p->eq_bass);
    p->engine.setEqOutput(p->eq_output);
    p->engine.setAftertouchAmount(p->aftertouch * 0.01f);
    sync_patch_panel(p);                          // FX knobs follow patch 1
    db_load_keywords(p);
    p->db_search = false;
    p->db_cat = 1;
    p->db_cat_page = 0;
    p->db_patch_page = 0;
    p->db_sel = 0;
    p->db_nav_pos = 0;
    DbFilter initial;
    initial.search = p->db_search;
    initial.kw_active = p->db_kw_active;
    initial.type = p->db_type;
    initial.cat = p->db_cat;
    initial.query = p->db_query;
    p->db_cats = build_db_categories(p, initial.search);
    p->db_rows = build_db_rows(p, initial, p->db_cats);
    p->db_pos_by_idx = build_pos_index(p, p->db_rows);
    if (const D5_Database::Entry* e = p->engine.database().find(p->engine.patchIndex()))
        set_bank_context(p, *e);
    p->db_thread = std::thread(db_worker_main, p);
    live_add(p);
    return p;
}

void destroy(void* inst) {
    D50_Plugin* p = static_cast<D50_Plugin*>(inst);
    if (!p) return;
    live_remove(p);
    {
        std::lock_guard<std::mutex> lk(p->db_mu);
        p->db_stop = true;
        p->db_cv.notify_all();
    }
    if (p->db_thread.joinable()) p->db_thread.join();
    if (p->midi_hub) {
        p->midi_hub->remove(&p->ext_midi);
        const int left = p->midi_hub->sink_count();
        log_line(p, "External MIDI instance removed; attached=%d; port %s",
                 left, left ? "kept" : "closed (last instance)");
        p->midi_hub.reset();
    }
    if (p->log_file) { std::fclose(p->log_file); p->log_file = nullptr; }
    delete p;
}

// M-One+ lifecycle: if the host unloads the library without calling destroy,
// retire the instances it left behind so the shared DB/PCM cache can release.
__attribute__((destructor)) static void d50_library_unload() {
    std::vector<D50_Plugin*> live;
    {
        std::lock_guard<std::mutex> lk(g_live_mu);
        live.swap(g_live);
    }
    for (D50_Plugin* p : live) destroy(p);
}

int cc_macro_value(int v) {
    if (v == 64) return 0;
    if (v < 64) return (v - 64) * 50 / 64;
    return (v - 64) * 50 / 63;
}

void apply_cc_target(D50_Plugin* p, CcTarget target, int value) {
    const int pct = value * 100 / 127;
    switch (target) {
        case CcTarget::Mod:
            p->mod_wheel = value;
            p->engine.setModWheel(value);
            ++p->display_rev;
            break;
        case CcTarget::Volume:
            p->volume = pct;
            p->engine.setVolume(p->volume);
            ++p->display_rev;
            break;
        case CcTarget::Balance:
            p->tone_balance = pct;
            p->engine.setToneBalance(p->tone_balance);
            ++p->display_rev;
            break;
        case CcTarget::Reverb:
            p->reverb = pct;
            p->engine.setReverb(p->reverb);
            ++p->display_rev;
            break;
        case CcTarget::Chorus:
            p->chorus = pct;
            p->engine.setChorus(p->chorus);
            ++p->display_rev;
            break;
        case CcTarget::Cutoff:
            p->engine.setMacro(D50_Engine::kMacCutoff, cc_macro_value(value));
            ++p->display_rev;
            break;
        case CcTarget::Resonance:
            p->engine.setMacro(D50_Engine::kMacResonance, cc_macro_value(value));
            ++p->display_rev;
            break;
        case CcTarget::Attack:
            p->engine.setMacro(D50_Engine::kMacAttack, cc_macro_value(value));
            ++p->display_rev;
            break;
        case CcTarget::Decay:
            p->engine.setMacro(D50_Engine::kMacDecay, cc_macro_value(value));
            ++p->display_rev;
            break;
        case CcTarget::Release:
            p->engine.setMacro(D50_Engine::kMacRelease, cc_macro_value(value));
            ++p->display_rev;
            break;
        case CcTarget::FilterEg:
            p->engine.setMacro(D50_Engine::kMacFilterEg, cc_macro_value(value));
            ++p->display_rev;
            break;
        case CcTarget::Bass:
            p->eq_bass = pct;
            p->engine.setEqBass(p->eq_bass);
            ++p->display_rev;
            break;
        case CcTarget::Treble:
            p->eq_treble = pct;
            p->engine.setEqTreble(p->eq_treble);
            ++p->display_rev;
            break;
        case CcTarget::Gain:
            p->eq_output = pct;
            p->engine.setEqOutput(p->eq_output);
            ++p->display_rev;
            break;
        case CcTarget::Aftertouch:
            // This CC dials the global D-50 Aftertouch amount, not the
            // pressure itself. Pressure is still 0xD0/0xA0.
            p->aftertouch = pct;
            p->engine.setAftertouchAmount(p->aftertouch * 0.01f);
            ++p->display_rev;
            break;
        case CcTarget::HoldPedal:
            p->engine.setSustain(value >= 64);
            break;
        case CcTarget::Sostenuto:
            p->engine.setSostenuto(value >= 64);
            break;
        case CcTarget::None:
            break;
    }
}

bool apply_program_change(D50_Plugin* p, int pc) {
    const int msb = p->pending_pc_msb;
    const int lsb = p->pending_pc_lsb;
    const int found = p->engine.database().findBankProgram(msb, lsb, pc);
    log_line(p, "PC apply: msb=%d lsb=%d pc=%d lookup=%d", msb, lsb, pc, found);
    if (!p->engine.selectBankProgram(msb, lsb, pc))
        return false;
    p->patch = p->engine.patchIndex();
    const D5_Database::Entry* e = p->engine.database().find(p->patch);
    if (e) set_bank_context(p, *e);
    db_focus_patch(p, p->patch);
    sync_patch_panel(p);
    log_line(p, "PC selected: idx=%d name=%s", p->patch, p->engine.patchName());
    return true;
}

void clear_pending_notes(D50_Plugin* p) {
    std::memset(p->pending_note_vel, 0, sizeof p->pending_note_vel);
}

void flush_pending_notes(D50_Plugin* p) {
    if (p->pending_pc >= 0) return;
    for (int n = 0; n < 128; ++n) {
        const uint8_t vel = p->pending_note_vel[n];
        if (!vel) continue;
        p->pending_note_vel[n] = 0;
        p->engine.noteOn(n, vel);
    }
}

void log_midi_rx(D50_Plugin* p, const uint8_t* msg, int len, const char* source) {
    if (!p || !p->log_file || !msg || len < 2) return;
    const int status = msg[0] & 0xF0;
    if (status == 0xC0 ||
        (status == 0xB0 && ((msg[1] & 0x7F) == 0 ||
                            (msg[1] & 0x7F) == 32 ||
                            (msg[1] & 0x7F) == 100))) {
        log_line(p, "MIDI %s rx: status=0x%02X data1=%d data2=%d len=%d",
                 source, msg[0], msg[1] & 0x7F,
                 len >= 3 ? (msg[2] & 0x7F) : -1, len);
    }
}

void process_midi(D50_Plugin* p, const uint8_t* msg, int len) {
    if (!p || !msg || len < 2) return;
    const int status = msg[0] & 0xF0;
    if (status == 0x90 && len >= 3) {
        const int note = msg[1] & 0x7F;
        const int vel = msg[2] & 0x7F;
        if (vel == 0) {
            p->pending_note_vel[note] = 0;
            p->engine.noteOff(note);
        } else if (p->pending_pc >= 0 || p->engine.patchPending()) {
            p->pending_note_vel[note] = static_cast<uint8_t>(vel);
        } else {
            p->engine.noteOn(note, vel);
        }
    } else if (status == 0x80) {
        const int note = msg[1] & 0x7F;
        p->pending_note_vel[note] = 0;
        p->engine.noteOff(note);
    } else if (status == 0xE0 && len >= 3) {
        const int bend = (msg[1] & 0x7F) | ((msg[2] & 0x7F) << 7);
        p->pitch_bend = bend;
        const float semis = ((bend - 8192) / 8192.0f) * p->engine.bendRangeSemis();
        p->engine.setPitchBendSemis(semis);
    } else if (status == 0xD0 && len >= 2) {
        const int value = msg[1] & 0x7F;
        p->last_channel_at = value;
        p->engine.setChannelAftertouch(value / 127.0f);
    } else if (status == 0xA0 && len >= 3) {
        const int note = msg[1] & 0x7F;
        const int value = msg[2] & 0x7F;
        p->last_poly_note = note;
        p->last_poly_at = value;
        p->engine.setNoteAftertouch(note, value / 127.0f);
    } else if (status == 0xB0 && len >= 3) {
        const int cc = msg[1] & 0x7F;
        const int value = msg[2] & 0x7F;
        if (cc == 0) {
            p->bank_msb = value;
            log_line(p, "MIDI CC0: msb=%d", value);
        } else if (cc == 32) {
            p->bank_lsb = value;
            log_line(p, "MIDI CC32: lsb=%d", value);
        } else if (cc == 100) {
            // Akai's PC path occasionally drops the actual Program Change;
            // CC100 carries the program number as a failsafe.
            log_line(p, "MIDI CC100: pc=%d bank_msb=%d bank_lsb=%d", value, p->bank_msb, p->bank_lsb);
            if (p->engine.selectBankProgram(p->bank_msb, p->bank_lsb, value)) {
                p->patch = p->engine.patchIndex();
                const D5_Database::Entry* e = p->engine.database().find(p->patch);
                if (e) set_bank_context(p, *e);
                db_focus_patch(p, p->patch);
                sync_patch_panel(p);
            }
        } else if (cc == 120 || cc == 123) {
            // All Sound Off / panic: do not leave long releases or latched
            // aftertouch pressure behind.
            clear_pending_notes(p);
            p->engine.allSoundOff();
            p->last_channel_at = p->last_poly_at = 0;
            p->last_poly_note = -1;
        } else if (cc == 121) {
            // Reset all controllers: wheel, hold, sostenuto and aftertouch.
            p->mod_wheel = 0;
            p->engine.setModWheel(0);
            p->last_channel_at = p->last_poly_at = 0;
            p->last_poly_note = -1;
            p->engine.resetAftertouch();
            p->engine.setSustain(false);
            p->engine.setSostenuto(false);
            ++p->display_rev;
        } else if (p->cc_targets[cc] != CcTarget::None) {
            apply_cc_target(p, p->cc_targets[cc], value);
        }
    } else if (status == 0xC0 && len >= 2) {
        // Force sends PC0 immediately before the real program change. Keep
        // only the last PC in a short window so the zero cannot start its patch.
        p->pending_pc = msg[1] & 0x7F;
        p->pending_pc_msb = p->bank_msb;
        p->pending_pc_lsb = p->bank_lsb;
        p->pending_pc_at = std::chrono::steady_clock::now();
        log_line(p, "MIDI PC: pc=%d captured_msb=%d captured_lsb=%d", p->pending_pc, p->pending_pc_msb, p->pending_pc_lsb);
    }
}

void midi(void* inst, const uint8_t* msg, int len) {
    D50_Plugin* p = static_cast<D50_Plugin*>(inst);
    if (!p || !msg || len < 2) return;
    log_midi_rx(p, msg, len, "host");
    process_midi(p, msg, len);
}

// Parameters whose values live in the state chunk. A host often writes its
// own defaults immediately after restoring a chunk; ignoring those for a
// moment keeps the restored values (EQ, FX, macros, voice mode, patch).
bool is_state_restored_param(const char* key) {
    static const char* const k[] = {
        "program", "sound", "bank_sound", "volume", "reverb", "chorus",
        "tone_balance", "reverb_type", "chorus_type", "chorus_rate",
        "chorus_depth", "fx", "reset_load", "voice_steal", "midi_ch", "eq_on",
        "eq_treble", "eq_bass", "eq_output", "mod", "aftertouch", "attack",
        "decay", "sustain", "release", "cutoff", "eg_int", "resonance"};
    for (const char* kk : k)
        if (std::strcmp(key, kk) == 0) return true;
    return false;
}

void set_param(void* inst, const char* key, const char* value) {
    D50_Plugin* p = static_cast<D50_Plugin*>(inst);
    if (!p || !key) return;
    if (std::strcmp(key, "state") == 0) { state_set(p, value); return; }
    // Force double-stop writes its "preset" parameter (our index-0 "patch")
    // instead of delivering CC120/123. Dexed+ treats that write as panic.
    if (std::strcmp(key, "patch") == 0) {
        clear_pending_notes(p);
        p->engine.allSoundOff();
        return;
    }
    // The limiter switch must always respond, including immediately after a
    // project/preset state restore.
    if (std::strcmp(key, "limiter") == 0) {
        p->engine.setLimiterEnabled(is_on(value));
        return;
    }
    // A host often writes its own defaults immediately after restoring a
    // chunk. Do not let those overwrite the restored values.
    if (std::chrono::steady_clock::now() - p->state_at <
            std::chrono::seconds(2) &&
        is_state_restored_param(key)) {
        if (std::strcmp(key, "midi_ch") == 0)
            log_line(p, "MIDI Ch ignored during state-restore guard: value=%s", value ? value : "");
        return;
    }
    if (std::strcmp(key, "midi_ch") == 0) {
        const int old = p->midi_ch;
        p->midi_ch = parse_midi_channel(value);
        p->ext_midi.set_channel(p->midi_ch);
        char nb[8];
        log_line(p, "MIDI Ch changed: old=%d new=%s (value=%s)", old,
                 midi_channel_name(p->midi_ch, nb, sizeof nb), value ? value : "");
        return;
    }
    if (std::strcmp(key, "aftertouch") == 0) {
        p->aftertouch = std::clamp(to_int(value), 0, 100);
        p->engine.setAftertouchAmount(p->aftertouch * 0.01f);
        return;
    }
    if (std::strcmp(key, "program") == 0 || std::strcmp(key, "sound") == 0) {
        const int idx = to_int(value);
        if (idx >= 1 && idx <= p->engine.patchCount() && p->engine.selectPatch(idx)) {
            p->patch = idx;
            const D5_Database::Entry* e = p->engine.database().find(idx);
            if (e) set_bank_context(p, *e);
            db_focus_patch(p, idx);
            sync_patch_panel(p);
        }
    } else if (std::strcmp(key, "prev") == 0) {
        if (is_trigger(value)) db_step(p, -1);
    } else if (std::strcmp(key, "next") == 0) {
        if (is_trigger(value)) db_step(p, 1);
    } else if (std::strcmp(key, "volume") == 0) {
        p->volume = std::clamp(to_int(value), 0, 100);
        p->engine.setVolume(p->volume);
    } else if (std::strcmp(key, "reverb") == 0) {
        p->reverb = std::clamp(to_int(value), 0, 100);
        p->engine.setReverb(p->reverb);
    } else if (std::strcmp(key, "chorus") == 0) {
        p->chorus = std::clamp(to_int(value), 0, 100);
        p->engine.setChorus(p->chorus);
    } else if (std::strcmp(key, "tone_balance") == 0) {
        p->tone_balance = std::clamp(to_int(value), 0, 100);
        p->engine.setToneBalance(p->tone_balance);
    } else if (std::strcmp(key, "reverb_type") == 0) {
        p->reverb_type = std::clamp(to_int(value), 0, 31);
        p->engine.setReverbType(p->reverb_type);
    } else if (std::strcmp(key, "chorus_type") == 0) {
        p->chorus_type = std::clamp(to_int(value), 0, 7);
        p->engine.setChorusType(p->chorus_type);
    } else if (std::strcmp(key, "chorus_rate") == 0) {
        p->chorus_rate = std::clamp(to_int(value), 0, 100);
        p->engine.setChorusRate(p->chorus_rate);
    } else if (std::strcmp(key, "chorus_depth") == 0) {
        p->chorus_depth = std::clamp(to_int(value), 0, 100);
        p->engine.setChorusDepth(p->chorus_depth);
    } else if (std::strcmp(key, "attack") == 0) {
        p->engine.setMacro(D50_Engine::kMacAttack, to_int(value));
        ++p->display_rev;
    } else if (std::strcmp(key, "decay") == 0) {
        p->engine.setMacro(D50_Engine::kMacDecay, to_int(value));
        ++p->display_rev;
    } else if (std::strcmp(key, "sustain") == 0) {
        p->engine.setMacro(D50_Engine::kMacSustain, to_int(value));
        ++p->display_rev;
    } else if (std::strcmp(key, "release") == 0) {
        p->engine.setMacro(D50_Engine::kMacRelease, to_int(value));
        ++p->display_rev;
    } else if (std::strcmp(key, "cutoff") == 0) {
        p->engine.setMacro(D50_Engine::kMacCutoff, to_int(value));
        ++p->display_rev;
    } else if (std::strcmp(key, "eg_int") == 0) {
        p->engine.setMacro(D50_Engine::kMacFilterEg, to_int(value));
        ++p->display_rev;
    } else if (std::strcmp(key, "resonance") == 0) {
        p->engine.setMacro(D50_Engine::kMacResonance, to_int(value));
        ++p->display_rev;
    } else if (std::strcmp(key, "mod") == 0) {
        p->mod_wheel = std::clamp(to_int(value), 0, 127);
        p->engine.setModWheel(p->mod_wheel);
    } else if (std::strcmp(key, "fx") == 0) {
        p->engine.setFxEnabled(is_on(value));
    } else if (std::strcmp(key, "reset_load") == 0) {
        p->engine.setResetLoad(is_on(value));
    } else if (std::strcmp(key, "reset") == 0) {
        if (is_trigger(value)) { p->engine.resetMacros(); ++p->display_rev; }
    } else if (std::strcmp(key, "export_favs") == 0) {
        if (is_trigger(value)) {
            std::lock_guard<std::mutex> lk(p->db_mu);
            p->db_export = true;
            p->db_cv.notify_one();
        }
    } else if (std::strcmp(key, "record_sound") == 0) {
        int pos = std::clamp(to_int(value), 0, 20000);
        int sel = -1;
        {
            std::lock_guard<std::mutex> lk(p->db_mu);
            if (p->db_rows.empty()) return;
            if (pos >= static_cast<int>(p->db_rows.size()))
                pos = static_cast<int>(p->db_rows.size()) - 1;
            p->db_nav_pos = pos;
            p->db_patch_page = pos / D50_Plugin::kPageRows;
            sel = pos % D50_Plugin::kPageRows;
            p->db_sel = sel;
        }
        db_select_patch_offset(p, pos);
    } else if (std::strcmp(key, "voice_steal") == 0) {
        p->voice_steal = is_on(value);
        p->engine.setSameNoteReuse(p->voice_steal);
    } else if (std::strcmp(key, "eq_on") == 0) {
        p->eq_on = is_on(value);
        p->engine.setEqEnabled(p->eq_on);
    } else if (std::strcmp(key, "eq_treble") == 0) {
        p->eq_treble = std::clamp(to_int(value), 0, 100);
        p->engine.setEqTreble(p->eq_treble);
        ++p->display_rev;
    } else if (std::strcmp(key, "eq_bass") == 0) {
        p->eq_bass = std::clamp(to_int(value), 0, 100);
        p->engine.setEqBass(p->eq_bass);
        ++p->display_rev;
    } else if (std::strcmp(key, "eq_output") == 0) {
        p->eq_output = std::clamp(to_int(value), 0, 100);
        p->engine.setEqOutput(p->eq_output);
        ++p->display_rev;
    } else if (std::strcmp(key, "db_cat_prev") == 0 || std::strcmp(key, "db_cat_next") == 0) {
        if (!is_trigger(value)) return;
        int c = 0, n = 0;
        {
            std::lock_guard<std::mutex> lk(p->db_mu);
            n = static_cast<int>(p->db_cats.size());
            c = p->db_cat + (key[7] == 'n' ? 1 : -1);
        }
        if (n <= 0) return;
        if (c < 0) c = n - 1;
        if (c >= n) c = 0;
        db_select_category(p, c);
    } else if (std::strcmp(key, "db_patch_prev") == 0 || std::strcmp(key, "db_patch_next") == 0) {
        if (!is_trigger(value)) return;
        db_step(p, key[9] == 'n' ? 1 : -1);
    } else if (std::strcmp(key, "prev_page") == 0 || std::strcmp(key, "next_page") == 0) {
        if (!is_trigger(value)) return;
        db_page_step(p, key[0] == 'n' ? 1 : -1);
    } else if (std::strcmp(key, "db_cat_page") == 0) {
        const int pages = std::max(1, (db_cat_count(p) + 15) / 16);
        std::lock_guard<std::mutex> lk(p->db_mu);
        p->db_cat_page = std::clamp(to_int(value), 1, pages) - 1;
    } else if (std::strcmp(key, "db_patch_page") == 0) {
        const int pages = std::max(1, (db_window_rows(p) + D50_Plugin::kPageRows - 1) / D50_Plugin::kPageRows);
        std::lock_guard<std::mutex> lk(p->db_mu);
        p->db_patch_page = std::clamp(to_int(value), 1, pages) - 1;
    } else if (std::strcmp(key, "db_random") == 0) {
        if (!is_trigger(value)) return;
        int pos = -1;
        {
            std::lock_guard<std::mutex> lk(p->db_mu);
            if (p->db_rows.empty()) return;
            pos = std::rand() % static_cast<int>(p->db_rows.size());
            p->db_nav_pos = pos;
            p->db_sel = pos % D50_Plugin::kPageRows;
            p->db_patch_page = pos / D50_Plugin::kPageRows;
        }
        db_select_patch_offset(p, pos);
    } else if (std::strcmp(key, "db_nav") == 0) {
        const int want = std::clamp(to_int(value), 0, 99);
        int d = want - p->last_db_nav;
        if (d > 50) d -= 100;
        if (d < -50) d += 100;
        p->last_db_nav = want;
        p->raw_db_nav = 50;
        if (d) db_nav_step(p, d > 0 ? 1 : -1);
    } else if (std::strcmp(key, "db_browse_mode") == 0) {
        const bool search = is_on(value);
        {
            std::lock_guard<std::mutex> lk(p->db_mu);
            p->db_search = search;
            p->db_cat = search ? 0 : 1;
            p->db_cat_page = 0;
                    p->db_patch_page = 0;
            p->db_sel = -1;
            p->db_query.clear();
            p->db_kw_active = false;
        }
        db_request(p);
    } else if (std::strcmp(key, "db_type_filter") == 0) {
        {
            const int v = value ? std::atoi(value) : 0;
            std::lock_guard<std::mutex> lk(p->db_mu);
            if ((value && (*value == 'P' || *value == 'p')) || v == 1) p->db_type = 1;
            else if ((value && (*value == 'C' || *value == 'c')) || v == 2) p->db_type = 2;
            else p->db_type = 0;
                    p->db_patch_page = 0;
            p->db_sel = -1;
        }
        db_request(p);
    } else if (std::strcmp(key, "db_fav") == 0) {
        const D5_Database::Entry* e = db_selected_entry(p);
        if (!e) return;
        {
            std::lock_guard<std::mutex> lk(p->db_mu);
            p->db_fav_idx = e->idx;
            p->db_fav_on = is_on(value);
            p->db_req = 2;
            p->db_cv.notify_one();
        }
    } else if (std::strcmp(key, "db_keyboard") == 0 || std::strcmp(key, "db_keyboard__open") == 0) {
        // Only the two CLOSE keys close the keyboard. Ignore a host-side
        // "off" from focus loss or an empty-area tap.
        if (is_on(value)) {
            {
                std::lock_guard<std::mutex> lk(p->db_mu);
                p->db_keyboard = true;
                p->db_search = true;
                p->db_kw_active = false;
                p->db_patch_page = 0;
                p->db_sel = -1;
                p->db_nav_pos = -1;
            }
            ++p->display_rev;
            db_request(p);
        }
    } else if (std::strcmp(key, "db_kbd_bg") == 0) {
        return;
    } else if (std::strcmp(key, "db_query") == 0) {
        {
            std::lock_guard<std::mutex> lk(p->db_mu);
            p->db_query = value ? value : "";
            p->db_kw_active = false;
                    p->db_patch_page = 0;
            p->db_sel = -1;
        }
        db_request(p);
    } else if (std::strncmp(key, "db_cat_slot_", 12) == 0) {
        const int slot = std::clamp(std::atoi(key + 12), 1, 16);
        int page = 0;
        {
            std::lock_guard<std::mutex> lk(p->db_mu);
            page = p->db_cat_page;
        }
        db_select_category(p, page * 16 + slot - 1);
    } else if (std::strncmp(key, "db_patch_slot_", 14) == 0) {
        const int slot = std::clamp(std::atoi(key + 14), 1, 48);
        int page = 0, pos = 0;
        {
            std::lock_guard<std::mutex> lk(p->db_mu);
            page = p->db_patch_page;
            pos = page * D50_Plugin::kPageRows + slot - 1;
            if (pos < 0 || pos >= static_cast<int>(p->db_rows.size())) {
                ++p->display_rev;   // force the empty tile's ON readback to 0
                return;
            }
        }
        db_select_patch_offset(p, pos);
    } else if (std::strncmp(key, "db_key_", 7) == 0) {
        static const char* const chars[40] = {
            "1","2","3","4","5","6","7","8","9","0",
            "Q","W","E","R","T","Y","U","I","O","P",
            "A","S","D","F","G","H","J","K","L","*",
            "Z","X","C","V","B","N","M","|","&","!"};
        if (!is_trigger(value)) return;
        const int n = std::atoi(key + 7);
        bool changed = false;
        {
            std::lock_guard<std::mutex> lk(p->db_mu);
            p->db_search = true;
            p->db_kw_active = false;
            if (n == 41) { p->db_keyboard = false; ++p->display_rev; return; }
            if (n == 42) { p->db_query.clear(); changed = true; }
            else if (n == 43) { if (!p->db_query.empty()) p->db_query.pop_back(); changed = true; }
            else if (n == 44) { if (p->db_query.size() < 60) p->db_query += ' '; changed = true; }
            else if (n == 45) {
                p->db_keyboard = false;
                            p->db_patch_page = 0;
                p->db_sel = -1;
                changed = true;
            } else if (n >= 1 && n <= 40) {
                if (p->db_query.size() < 60) p->db_query += chars[n - 1];
                changed = true;
            } else return;
            if (n != 45) {
                            p->db_patch_page = 0;
                p->db_sel = -1;
            }
        }
        if (changed) {
            ++p->display_rev;
            db_request(p);
        }
        return;
    }
}

int get_param(void* inst, const char* key, char* buf, int buf_len) {
    D50_Plugin* p = static_cast<D50_Plugin*>(inst);
    if (!p || !key) return 0;
    if (std::strcmp(key, "state") == 0) return state_get(p, buf, buf_len);

    if (std::strcmp(key, "name") == 0) return put_text_c(p->engine.patchName(), buf, buf_len);
    if (std::strcmp(key, "patch") == 0)
        return put_int(p->engine.patchIndex(), buf, buf_len);
    if (std::strcmp(key, "number") == 0) {
        char text[16];
        std::snprintf(text, sizeof text, "%03d", p->engine.patchIndex());
        return put_text_c(text, buf, buf_len);
    }
    if (std::strcmp(key, "volume") == 0) return put_int(p->volume, buf, buf_len);
    if (std::strcmp(key, "reverb") == 0) return put_int(p->reverb, buf, buf_len);
    if (std::strcmp(key, "chorus") == 0) return put_int(p->chorus, buf, buf_len);
    if (std::strcmp(key, "tone_balance") == 0)
        return put_int(p->tone_balance, buf, buf_len);
    if (std::strcmp(key, "reverb_type") == 0)
        return put_int(p->engine.reverbType(), buf, buf_len);
    if (std::strcmp(key, "chorus_type") == 0)
        return put_int(p->engine.chorusType(), buf, buf_len);
    if (std::strcmp(key, "chorus_rate") == 0)
        return put_int(p->engine.chorusRate(), buf, buf_len);
    if (std::strcmp(key, "chorus_depth") == 0)
        return put_int(p->engine.chorusDepth(), buf, buf_len);
    if (std::strcmp(key, "sound") == 0)
        return put_int(p->engine.patchIndex(), buf, buf_len);
    if (std::strcmp(key, "bank_sound") == 0)
        return put_int(p->bank_sound, buf, buf_len);
    if (std::strcmp(key, "record_sound") == 0) {
        std::unique_lock<std::mutex> lk(p->db_mu, std::try_to_lock);
        if (!lk.owns_lock()) return put_int(0, buf, buf_len);
        int pos = p->db_nav_pos;
        if (pos < 0 && p->db_sel >= 0)
            pos = p->db_patch_page * D50_Plugin::kPageRows + p->db_sel;
        return put_int(pos < 0 ? 0 : pos, buf, buf_len);
    }
    if (std::strcmp(key, "attack") == 0)
        return put_int(p->engine.macro(D50_Engine::kMacAttack), buf, buf_len);
    if (std::strcmp(key, "decay") == 0)
        return put_int(p->engine.macro(D50_Engine::kMacDecay), buf, buf_len);
    if (std::strcmp(key, "sustain") == 0)
        return put_int(p->engine.macro(D50_Engine::kMacSustain), buf, buf_len);
    if (std::strcmp(key, "release") == 0)
        return put_int(p->engine.macro(D50_Engine::kMacRelease), buf, buf_len);
    if (std::strcmp(key, "cutoff") == 0)
        return put_int(p->engine.macro(D50_Engine::kMacCutoff), buf, buf_len);
    if (std::strcmp(key, "eg_int") == 0)
        return put_int(p->engine.macro(D50_Engine::kMacFilterEg), buf, buf_len);
    if (std::strcmp(key, "resonance") == 0)
        return put_int(p->engine.macro(D50_Engine::kMacResonance), buf, buf_len);
    if (std::strcmp(key, "mod") == 0)
        return put_int(p->mod_wheel, buf, buf_len);
    if (std::strcmp(key, "pitch_bend") == 0)
        return put_int(p->pitch_bend, buf, buf_len);
    if (std::strcmp(key, "midi_ch") == 0) {
        char t[8];
        return put_text_c(midi_channel_name(p->midi_ch, t, sizeof t), buf, buf_len);
    }
    if (std::strcmp(key, "aftertouch") == 0)
        return put_int(p->aftertouch, buf, buf_len);
    if (std::strcmp(key, "build") == 0 ||
        std::strcmp(key, "build_display") == 0) {
        char text[64];
        std::snprintf(text, sizeof text, "Build: %s", D50_BUILD_ID);
        return put_text_c(text, buf, buf_len);
    }
    if (std::strcmp(key, "at_channel") == 0)
        return put_int(p->last_channel_at, buf, buf_len);
    if (std::strcmp(key, "at_poly") == 0)
        return put_int(p->last_poly_at, buf, buf_len);
    if (std::strcmp(key, "at_note") == 0)
        return put_int(p->last_poly_note, buf, buf_len);
    if (std::strcmp(key, "fx") == 0)
        return put_text_c(p->engine.fxEnabled() ? "On" : "Off", buf, buf_len);
    if (std::strcmp(key, "reset_load") == 0)
        return put_text_c(p->engine.resetLoad() ? "On" : "Off", buf, buf_len);
    if (std::strcmp(key, "reset") == 0)
        return put_text_c("0", buf, buf_len);
    if (std::strcmp(key, "export_favs") == 0)
        return put_text_c("0", buf, buf_len);
    if (std::strcmp(key, "voices") == 0)
        return put_int(p->engine.activeVoices(), buf, buf_len);

    if (std::strncmp(key, "db_cat_slot_", 12) == 0) {
        const int slot = std::clamp(std::atoi(key + 12), 1, 16);
        int ci = -1, cat = -1;
        char name[96] = {};
        {
            std::unique_lock<std::mutex> lk(p->db_mu, std::try_to_lock);
            if (!lk.owns_lock())
                return put_text_c(std::strstr(key, "_on") ? "0" : "", buf, buf_len);
            ci = p->db_cat_page * 16 + slot - 1;
            cat = p->db_cat;
            if (ci >= 0 && ci < static_cast<int>(p->db_cats.size()))
                std::snprintf(name, sizeof name, "%s",
                              p->db_cats[static_cast<size_t>(ci)].name.c_str());
        }
        if (std::strstr(key, "_on")) return put_text_c(ci == cat ? "1" : "0", buf, buf_len);
        return put_text_c(name, buf, buf_len);
    }
    if (std::strncmp(key, "db_patch_slot_", 14) == 0) {
        const int slot = std::clamp(std::atoi(key + 14), 1, 48);
        int off = 0, row = -1, total = 0, selected = -1;
        {
            std::unique_lock<std::mutex> lk(p->db_mu, std::try_to_lock);
            if (!lk.owns_lock())
                return put_text_c(std::strstr(key, "_on") ? "0" : "", buf, buf_len);
            total = static_cast<int>(p->db_rows.size());
            off = p->db_patch_page * D50_Plugin::kPageRows + slot - 1;
            selected = p->db_patch_page * D50_Plugin::kPageRows + p->db_sel;
            if (off >= 0 && off < total)
                row = p->db_rows[static_cast<size_t>(off)];
        }
        if (std::strstr(key, "_on")) {
            // Empty slots have no row: report OFF even if the host still
            // focuses the tapped tile.
            if (row < 0 || off >= total)
                return put_text_c("0", buf, buf_len);
            return put_text_c(selected == off ? "1" : "0", buf, buf_len);
        }
        const auto& es = entries(p);
        return put_text_c(row >= 0 && row < static_cast<int>(es.size())
                              ? es[static_cast<size_t>(row)].name.c_str() : "",
                          buf, buf_len);
    }
    if (std::strcmp(key, "db_cat_page") == 0) {
        std::unique_lock<std::mutex> lk(p->db_mu, std::try_to_lock);
        if (!lk.owns_lock()) return put_int(1, buf, buf_len);
        return put_int(p->db_cat_page + 1, buf, buf_len);
    }
    if (std::strcmp(key, "db_patch_page") == 0) {
        std::unique_lock<std::mutex> lk(p->db_mu, std::try_to_lock);
        if (!lk.owns_lock()) return put_int(1, buf, buf_len);
        return put_int(p->db_patch_page + 1, buf, buf_len);
    }
    if (std::strcmp(key, "db_cat_page_display") == 0) {
        std::unique_lock<std::mutex> lk(p->db_mu, std::try_to_lock);
        if (!lk.owns_lock()) return put_text_c("PAGE -/-", buf, buf_len);
        char text[32];
        std::snprintf(text, sizeof text, "PAGE %d/%d", p->db_cat_page + 1,
                      std::max(1, (static_cast<int>(p->db_cats.size()) + 15) / 16));
        return put_text_c(text, buf, buf_len);
    }
    if (std::strcmp(key, "db_patch_page_display") == 0) {
        std::unique_lock<std::mutex> lk(p->db_mu, std::try_to_lock);
        if (!lk.owns_lock()) return put_text_c("PAGE -/-", buf, buf_len);
        char text[32];
        const int nwin = db_window_rows_locked(p);
        std::snprintf(text, sizeof text, "PAGE %d/%d", p->db_patch_page + 1,
                      std::max(1, (nwin + D50_Plugin::kPageRows - 1) /
                                       D50_Plugin::kPageRows));
        return put_text_c(text, buf, buf_len);
    }
    if (std::strcmp(key, "db_name") == 0) {
        std::unique_lock<std::mutex> lk(p->db_mu, std::defer_lock);
        const D5_Database::Entry* e = db_selected_entry_try(p, lk);
        return put_text_c(e ? e->name.c_str() : p->engine.patchName(), buf, buf_len);
    }
    if (std::strcmp(key, "db_addr") == 0) {
        std::unique_lock<std::mutex> lk(p->db_mu, std::defer_lock);
        const D5_Database::Entry* e = db_selected_entry_try(p, lk);
        if (!e) return put_text_c("---", buf, buf_len);
        char text[32];
        std::snprintf(text, sizeof text, "%03d:%03d:%03d", e->msb, e->lsb, e->pc);
        return put_text_c(text, buf, buf_len);
    }
    if (std::strcmp(key, "db_info") == 0) {
        std::unique_lock<std::mutex> lk(p->db_mu, std::try_to_lock);
        if (!lk.owns_lock()) return put_text_c("Showing -", buf, buf_len);
        const int total = static_cast<int>(p->db_rows.size());
        if (total <= 0) return put_text_c("No patches", buf, buf_len);
        const int start = p->db_patch_page * D50_Plugin::kPageRows + 1;
        const int end = std::min(total, start + D50_Plugin::kPageRows - 1);
        char text[96];
        std::snprintf(text, sizeof text, "Showing %d - %d of %d", start, end, total);
        return put_text_c(text, buf, buf_len);
    }
    if (std::strcmp(key, "voice_steal") == 0)
        return put_text_c(p->voice_steal ? "On" : "Off", buf, buf_len);
    if (std::strcmp(key, "limiter") == 0)
        return put_text_c(p->engine.limiterEnabled() ? "On" : "Off", buf, buf_len);
    if (std::strcmp(key, "eq_on") == 0)
        return put_text_c(p->eq_on ? "On" : "Off", buf, buf_len);
    if (std::strcmp(key, "eq_treble_display") == 0) {
        char t[24];
        std::snprintf(t, sizeof t, "%.1f", (p->eq_treble - 50) * 0.24);
        return put_text_c(t, buf, buf_len);
    }
    if (std::strcmp(key, "eq_bass_display") == 0) {
        char t[24];
        std::snprintf(t, sizeof t, "%.1f", (p->eq_bass - 50) * 0.24);
        return put_text_c(t, buf, buf_len);
    }
    if (std::strcmp(key, "eq_output_display") == 0) {
        char t[24];
        std::snprintf(t, sizeof t, "%.1f", (p->eq_output - 50) * 0.36);
        return put_text_c(t, buf, buf_len);
    }
    if (std::strcmp(key, "tone_balance_display") == 0) {
        char t[16];
        std::snprintf(t, sizeof t, "%d", p->tone_balance - 50);
        return put_text_c(t, buf, buf_len);
    }
    if (std::strcmp(key, "eq_treble") == 0)
        return put_int(p->eq_treble, buf, buf_len);
    if (std::strcmp(key, "eq_bass") == 0)
        return put_int(p->eq_bass, buf, buf_len);
    if (std::strcmp(key, "eq_output") == 0)
        return put_int(p->eq_output, buf, buf_len);
    if (std::strcmp(key, "clip") == 0)
        return put_text_c(p->engine.clipActive() ? "1" : "0", buf, buf_len);
    if (std::strcmp(key, "clip_display") == 0)
        return put_text_c(p->engine.clipActive() ? "CLIP" : "", buf, buf_len);
    if (std::strcmp(key, "db_browse_mode") == 0) {
        std::lock_guard<std::mutex> lk(p->db_mu);
        return put_text_c(p->db_search ? "Search" : "Categories", buf, buf_len);
    }
    if (std::strcmp(key, "db_browse_mode_on") == 0) {
        std::lock_guard<std::mutex> lk(p->db_mu);
        return put_text_c(p->db_search ? "1" : "0", buf, buf_len);
    }
    if (std::strcmp(key, "db_type_filter") == 0) {
        std::lock_guard<std::mutex> lk(p->db_mu);
        return put_text_c(p->db_type == 1 ? "P" : p->db_type == 2 ? "C" : "A", buf, buf_len);
    }
    if (std::strcmp(key, "db_query") == 0) {
        char text[96];
        {
            std::lock_guard<std::mutex> lk(p->db_mu);
            std::snprintf(text, sizeof text, "%s%s", p->db_query.c_str(),
                          p->db_keyboard ? "_" : "");
        }
        return put_text_c(text, buf, buf_len);
    }
    if (std::strcmp(key, "db_fav") == 0) {
        const D5_Database::Entry* e = db_selected_entry(p);
        return put_text_c(e && e->favorite ? "1" : "0", buf, buf_len);
    }
    if (std::strcmp(key, "db_keyboard") == 0 || std::strcmp(key, "db_keyboard_on") == 0 ||
        std::strcmp(key, "db_keyboard__open") == 0)
        return put_text_c(p->db_keyboard ? "1" : "0", buf, buf_len);
    if (std::strcmp(key, "db_nav") == 0)
        return put_text_c("50", buf, buf_len);
    if (std::strcmp(key, "display_rev") == 0) {
        // Fold the clip light into the revision: the wrapper re-reads values
        // when this changes, so the indicator lights and clears on its own.
        const long long rev = static_cast<long long>(p->display_rev) +
                              static_cast<long long>(p->engine.clipRevision()) * 2 +
                              (p->engine.clipActive() ? 1 : 0);
        return put_int(rev, buf, buf_len);
    }
    return 0;
}

void render(void* inst, int16_t* out, int frames) {
    D50_Plugin* p = static_cast<D50_Plugin*>(inst);
    if (!p || !out) return;
    D50_MidiEvent ev;
    while (p->ext_midi.pop(ev)) {
        uint8_t m[3] = {ev.status, ev.d1, ev.d2};
        log_midi_rx(p, m, ev.len, "ext");
        process_midi(p, m, ev.len);
    }
    if (p->pending_pc >= 0 &&
        std::chrono::steady_clock::now() - p->pending_pc_at >=
            std::chrono::milliseconds(30)) {
        const int pc = p->pending_pc;
        p->pending_pc = -1;
        if (!apply_program_change(p, pc)) flush_pending_notes(p);
    }
    p->engine.render(out, frames);
    if (p->engine.takePatchApplied()) flush_pending_notes(p);
}

const mpc_engine_t kEngine = {create, destroy, midi, set_param, get_param, render, nullptr};

}  // namespace

extern "C" const mpc_engine_t* mpc_engine(void) { return &kEngine; }
