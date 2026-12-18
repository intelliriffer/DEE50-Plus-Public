// SPDX-License-Identifier: GPL-3.0-or-later

#include "d5/d5_database.h"

#include <cstring>
#include <mutex>

#include "db/sqlite3.h"

struct D5_Database::Shared {
    std::vector<Entry> entries;
    std::vector<Category> categories;
    std::unordered_map<uint32_t, int> bank;
};

namespace {

std::mutex g_cache_mu;
std::shared_ptr<D5_Database::Shared> g_cache;
std::string g_cache_path;
const std::vector<D5_Database::Entry> kNoEntries;
const std::vector<D5_Database::Category> kNoCategories;

uint32_t bank_key(int msb, int lsb, int pc) {
    return (static_cast<uint32_t>(msb & 0x7f) << 16) |
           (static_cast<uint32_t>(lsb & 0x7f) << 8) |
           static_cast<uint32_t>(pc & 0x7f);
}

}  // namespace

D5_Database::~D5_Database() { close(); }

bool D5_Database::open(const char* path) {
    close();
    if (!path) return false;
    if (sqlite3_open_v2(path, &db_, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        close();
        return false;
    }
    path_ = path;
    return true;
}

void D5_Database::close() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

int D5_Database::count() const {
    if (shared_) return static_cast<int>(shared_->entries.size());
    if (!db_) return 0;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM PATCH", -1, &stmt,
                           nullptr) != SQLITE_OK) {
        return 0;
    }
    int n = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) n = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return n;
}

const std::vector<D5_Database::Entry>& D5_Database::entries() const {
    return shared_ ? shared_->entries : kNoEntries;
}

const std::vector<D5_Database::Category>& D5_Database::categories() const {
    return shared_ ? shared_->categories : kNoCategories;
}

const D5_Database::Entry* D5_Database::find(int idx) const {
    if (!shared_ || idx < 1 || idx > static_cast<int>(shared_->entries.size()))
        return nullptr;
    const Entry& e = shared_->entries[static_cast<size_t>(idx - 1)];
    return e.idx == idx ? &e : nullptr;
}

int D5_Database::findPatchBytes(const uint8_t* raw) const {
    if (!shared_ || !raw) return -1;
    for (const Entry& e : shared_->entries)
        if (std::memcmp(e.bytes.data(), raw, e.bytes.size()) == 0) return e.idx;
    return -1;
}

void D5_Database::clearCache() {
    std::lock_guard<std::mutex> lk(g_cache_mu);
    if (g_cache) {
        // The last engine still has a shared_ptr to this data in its member.
        // Empty it here so the allocation is actually returned before the
        // caller's malloc_trim, rather than after the engine member dies.
        g_cache->entries.clear();
        g_cache->entries.shrink_to_fit();
        g_cache->categories.clear();
        g_cache->categories.shrink_to_fit();
        g_cache->bank.clear();
        g_cache->bank.rehash(0);
    }
    g_cache.reset();
    g_cache_path.clear();
}

int D5_Database::findBankProgram(int msb, int lsb, int pc) const {
    if (!shared_) return -1;
    const auto it = shared_->bank.find(bank_key(msb, lsb, pc));
    return it == shared_->bank.end() ? -1 : it->second;
}

bool D5_Database::loadAll() {
    if (!db_) return false;
    {
        std::lock_guard<std::mutex> lk(g_cache_mu);
        if (g_cache && g_cache_path == path_) {
            shared_ = g_cache;
            return !shared_->entries.empty();
        }
    }

    auto s = std::make_shared<Shared>();
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_,
                           "SELECT IDX, NAME, CATEGORY, KWCAT, MSB, LSB, PC,"
                           " ISFAVORITE, VALUE FROM PATCH ORDER BY IDX",
                           -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const void* blob = sqlite3_column_blob(stmt, 8);
        const int len = sqlite3_column_bytes(stmt, 8);
        if (!blob || len != 448) continue;
        Entry e;
        e.idx = sqlite3_column_int(stmt, 0);
        const unsigned char* name = sqlite3_column_text(stmt, 1);
        const unsigned char* cat = sqlite3_column_text(stmt, 2);
        const unsigned char* kw = sqlite3_column_text(stmt, 3);
        e.name = name ? reinterpret_cast<const char*>(name) : "";
        e.category = cat ? reinterpret_cast<const char*>(cat) : "";
        e.kwcat = kw ? reinterpret_cast<const char*>(kw) : "";
        e.msb = sqlite3_column_int(stmt, 4);
        e.lsb = sqlite3_column_int(stmt, 5);
        e.pc = sqlite3_column_int(stmt, 6);
        e.favorite = sqlite3_column_int(stmt, 7) != 0;
        std::memcpy(e.bytes.data(), blob, 448);
        s->entries.push_back(std::move(e));
    }
    sqlite3_finalize(stmt);
    if (s->entries.empty()) return false;

    for (int i = 0; i < static_cast<int>(s->entries.size()); ++i) {
        const Entry& e = s->entries[static_cast<size_t>(i)];
        if (s->categories.empty() || s->categories.back().name != e.category) {
            s->categories.push_back(Category{e.category, i, 1});
        } else {
            ++s->categories.back().count;
        }
        const uint32_t key = bank_key(e.msb, e.lsb, e.pc);
        s->bank.emplace(key, e.idx);
    }

    {
        std::lock_guard<std::mutex> lk(g_cache_mu);
        if (!g_cache) {
            g_cache = s;
            g_cache_path = path_;
        } else if (g_cache_path == path_) {
            s = g_cache;   // another instance loaded first
        }
    }
    shared_ = std::move(s);
    return true;
}

bool D5_Database::setFavorite(int idx, bool on) {
    if (!shared_ || idx < 1 || idx > static_cast<int>(shared_->entries.size()))
        return false;
    Entry& e = shared_->entries[static_cast<size_t>(idx - 1)];
    if (e.idx != idx) return false;
    e.favorite = on;
    if (path_.empty()) return true;
    sqlite3* w = nullptr;
    if (sqlite3_open_v2(path_.c_str(), &w, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK) {
        if (w) sqlite3_close(w);
        return false;
    }
    sqlite3_stmt* stmt = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(w, "UPDATE PATCH SET ISFAVORITE=? WHERE IDX=?",
                           -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, on ? 1 : 0);
        sqlite3_bind_int(stmt, 2, idx);
        ok = sqlite3_step(stmt) == SQLITE_DONE;
    }
    if (stmt) sqlite3_finalize(stmt);
    sqlite3_close(w);
    return ok;
}

bool D5_Database::readPatch(int idx, uint8_t* out, std::string* name) const {
    if (!out) return false;
    if (shared_) {
        const Entry* e = find(idx);
        if (!e) return false;
        std::memcpy(out, e->bytes.data(), 448);
        if (name) *name = e->name;
        return true;
    }
    if (!db_) return false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT VALUE, NAME FROM PATCH WHERE IDX = ?",
                           -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_int(stmt, 1, idx);
    bool ok = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const void* blob = sqlite3_column_blob(stmt, 0);
        const int len = sqlite3_column_bytes(stmt, 0);
        if (blob && len == 448) {
            std::memcpy(out, blob, 448);
            if (name) {
                const unsigned char* text = sqlite3_column_text(stmt, 1);
                *name = text ? reinterpret_cast<const char*>(text) : "";
            }
            ok = true;
        }
    }
    sqlite3_finalize(stmt);
    return ok;
}
