// SPDX-License-Identifier: GPL-3.0-or-later
//
// Minimal read-only access to the generated D-50 patch database.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct sqlite3;

class D5_Database {
public:
    struct Entry {
        int idx = 0;
        std::string name;
        std::string category;   // author/folder category
        std::string kwcat;      // instrument keyword category
        int msb = 0, lsb = 0, pc = 0;
        bool favorite = false;
        std::array<uint8_t, 448> bytes{};
    };

    struct Category {
        std::string name;
        int first = 0;   // index into entries()
        int count = 0;
    };

    struct Shared;   // process-wide immutable patch set (see loadAll)
    D5_Database() = default;
    ~D5_Database();

    D5_Database(const D5_Database&) = delete;
    D5_Database& operator=(const D5_Database&) = delete;

    bool open(const char* path);
    void close();
    bool isOpen() const { return db_ != nullptr; }

    int count() const;

    // Hold the whole patch set in memory. After this, readPatch() and the
    // DB-tab queries never touch SQLite, so none of them can run on the
    // audio path or under the audio lock.
    bool loadAll();
    bool loaded() const { return count() > 0; }
    const std::vector<Entry>& entries() const;
    const std::vector<Category>& categories() const;
    const Entry* find(int idx) const;
    // MSB/LSB/PC address from the bank map; -1 when the address is absent.
    int findBankProgram(int msb, int lsb, int pc) const;
    // Release the process-wide loaded patch cache (last engine instance).
    static void clearCache();
    // Exact 448-byte snapshot lookup; indexes are not stable across DB rebuilds.
    int findPatchBytes(const uint8_t* raw) const;
    bool setFavorite(int idx, bool on);

    // IDX is the PATCH primary key; the VALUE blob must be 448 bytes.
    // Returns false for a missing row or a malformed record, and leaves
    // `out` untouched in that case.
    bool readPatch(int idx, uint8_t* out, std::string* name) const;

private:
    sqlite3* db_ = nullptr;
    std::string path_{};
    std::shared_ptr<Shared> shared_{};
};
