// The pairs in the settings storage, at both ends (src/pair_esp.cpp and the
// base station's src/pair_store.cpp), over an NVS that fails when told to: a
// pair that cannot be read is damaged, never gone, and nothing counts as
// stored or erased that is not.
#include <stdio.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

#include "../../basestation/station/src/pair_store.h"
#include "nvs.h"
#include "pair_esp.h"
#include "rng.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;
static std::map<std::string, Bytes> flash, open_;   // what is committed; what the open handle has
static std::string space, failOn;                   // the call that fails
static bool exists = true;
static esp_err_t fault(const char* call) { return failOn == call ? ESP_FAIL : ESP_OK; }

esp_err_t nvs_open(const char* name, nvs_open_mode_t mode, nvs_handle_t* h) {
    if (fault("open")) return ESP_FAIL;
    if (!exists && mode == NVS_READONLY) return ESP_ERR_NVS_NOT_FOUND;
    space = std::string(name) + "/";
    open_ = flash;
    *h = 1;
    return ESP_OK;
}
void nvs_close(nvs_handle_t) {}
esp_err_t nvs_commit(nvs_handle_t) { return fault("commit") ? ESP_FAIL : (flash = open_, ESP_OK); }
static esp_err_t set(const char* key, const void* d, size_t n) {
    if (fault("set")) return ESP_FAIL;
    open_[space + key].assign((const uint8_t*)d, (const uint8_t*)d + n);
    return ESP_OK;
}
static esp_err_t get(const char* key, void* out, size_t* n) {
    if (fault("get")) return ESP_FAIL;
    auto at = open_.find(space + key);
    if (at == open_.end()) return ESP_ERR_NVS_NOT_FOUND;
    if (at->second.size() > *n) return ESP_ERR_NVS_INVALID_LENGTH;
    memcpy(out, at->second.data(), *n = at->second.size());
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t, const char* key, const void* d, size_t n) { return set(key, d, n); }
esp_err_t nvs_get_blob(nvs_handle_t, const char* key, void* out, size_t* n) { return get(key, out, n); }
esp_err_t nvs_set_str(nvs_handle_t, const char* key, const char* s) { return set(key, s, strlen(s) + 1); }
esp_err_t nvs_get_str(nvs_handle_t, const char* key, char* out, size_t* n) { return get(key, out, n); }
esp_err_t nvs_set_u8(nvs_handle_t, const char* key, uint8_t v) { return set(key, &v, 1); }
esp_err_t nvs_get_u8(nvs_handle_t, const char* key, uint8_t* out) {
    size_t n = 1;
    return fault("get u8") ? ESP_FAIL : get(key, out, &n);
}
esp_err_t nvs_find_key(nvs_handle_t, const char* key, nvs_type_t* type) {
    CHECK(!type);
    return open_.count(space + key) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
esp_err_t nvs_erase_key(nvs_handle_t, const char* key) {
    if (fault(!strcmp(key, "owner") || !strcmp(key, "lentname") ? "erase name" : "erase")) return ESP_FAIL;
    return open_.erase(space + key) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}

// The source of random numbers: whether it runs, what it gave, how long it had.
static bool running;
static unsigned reads, waited;
static int changed = -1;   // this read gives something else
void bootloader_random_enable() { running = true; }
void bootloader_random_disable() { running = false; }
void esp_fill_random(void* out, size_t n) {
    CHECK(running && n == rng::kSeed);
    memset(out, 0x5A, n);
    if ((int)reads++ == changed) *(uint8_t*)out ^= 1;
}
void esp_rom_delay_us(uint32_t us) { waited += us; }

static const uint8_t kOne[pairing::kRecordBytes] = {1, 2, 3}, kTwo[pairing::kRecordBytes] = {9, 8, 7};

static void timer() {
    pairesp::Store s;
    pairesp::Store::Loaded got;
    const auto holds = [&](const uint8_t (&r)[pairing::kRecordBytes], const char* name) {
        s.load(got);
        return got.n == sizeof r && !memcmp(got.record, r, sizeof r) && !strcmp(got.name, name);
    };
    const auto size = [&] { return s.load(got), got.n; };
    exists = false;
    CHECK(!size());
    exists = true;
    CHECK(!size() && s.erase());
    CHECK(s.save(kOne, sizeof kOne) && s.saveName("Kim") && holds(kOne, "Kim"));
    for (const char* f : {"open", "get"}) {
        failOn = f;
        CHECK(size() == 1);
    }
    for (const char* f : {"open", "set", "commit"}) {
        failOn = f;
        CHECK(!s.save(kTwo, sizeof kTwo) && !s.saveName("Bo") && !s.move(kTwo, sizeof kTwo));
    }
    for (const char* f : {"open", "erase", "commit"}) {
        failOn = f;
        CHECK(!s.erase());
    }
    failOn = "";
    CHECK(holds(kOne, "Kim"));
    // Whether others may use it: kept as the name is, and not for the next owner.
    CHECK(!got.onlyOwn && s.saveOnlyOwn(true) && holds(kOne, "Kim") && got.onlyOwn);
    for (const char* f : {"open", "erase", "commit"}) {
        failOn = f;
        CHECK(!s.saveOnlyOwn(false));
    }
    failOn = "";
    CHECK(s.move(kTwo, sizeof kTwo) && holds(kTwo, "Kim") && got.onlyOwn && s.saveOnlyOwn(false) && s.saveOnlyOwn(false) && holds(kTwo, "Kim") && !got.onlyOwn);
    CHECK(s.saveOnlyOwn(true) && s.save(kOne, sizeof kOne) && holds(kOne, "") && !got.onlyOwn && s.saveName("Kim"));
    // Moved: the name stays.
    CHECK(s.move(kTwo, sizeof kTwo) && holds(kTwo, "Kim"));
    // The pair is gone but its name could not be erased: it is not the next
    // pair's, and that one is not stored with it.
    failOn = "erase name";
    s.erase();
    CHECK(!s.save(kTwo, sizeof kTwo));
    failOn = "";
    CHECK(s.save(kTwo, sizeof kTwo) && holds(kTwo, ""));
    // What firmware that lent the timer left behind goes at the first start,
    // and the owner stays, whether they were kept or not.
    CHECK(s.saveName("Kim"));
    const auto whole = flash;
    auto old = flash;
    const std::string at = flash.begin()->first.substr(0, flash.begin()->first.find('/') + 1);
    old[at + "lent"] = Bytes(kOne, kOne + sizeof kOne), old[at + "lentname"] = {'A', 0}, old[at + "kept"] = {1};
    flash = old;
    for (const char* f : {"erase", "commit"}) {   // not this time: the owner is there all the same
        failOn = f;
        CHECK(holds(kTwo, "Kim"));
    }
    failOn = "";
    CHECK(holds(kTwo, "Kim") && flash == whole);
    CHECK(s.erase() && !size() && flash.empty() && s.save(kOne, sizeof kOne) && holds(kOne, ""));
    pairesp::noteErased();
    CHECK(pairesp::erased() && s.save(kOne, sizeof kOne) && !pairesp::erased());
}

static void station() {
    using base::Pairs;
    flash.clear();
    PairStore s;
    uint8_t r[Pairs::kStored], one[Pairs::kStored] = {1, 2, 3}, two[Pairs::kStored] = {9, 8, 7};
    char name[pairing::kOwnerBytes + 1] = "x";
    exists = false;
    for (unsigned k = 0; k < Pairs::kPlaces; ++k) CHECK(!s.load(k, r));
    CHECK(s.loadUse() >= Pairs::kTimers);
    exists = true;
    for (unsigned k = 0; k < Pairs::kPlaces; ++k) {
        one[4] = two[4] = (uint8_t)k;
        CHECK(!s.load(k, r) && s.save(k, nullptr, 0));   // nothing there to erase
        CHECK(s.save(k, one, sizeof one) && s.load(k, r) == sizeof r && !memcmp(r, one, sizeof r));
        for (const char* f : {"open", "get"}) {
            failOn = f;
            CHECK(s.load(k, r) == 1);
        }
        for (const char* f : {"open", "set", "commit"}) {
            failOn = f;
            CHECK(!s.save(k, two, sizeof two));
        }
        for (const char* f : {"open", "erase", "commit"}) {
            failOn = f;
            CHECK(!s.save(k, nullptr, 0));
        }
        failOn = "";
        CHECK(s.load(k, r) == sizeof r && !memcmp(r, one, sizeof r));
    }
    for (unsigned k = 0; k < Pairs::kPlaces; ++k) CHECK(s.load(k, r) == sizeof r && r[4] == k);   // each its own
    CHECK(s.save(Pairs::kPending, nullptr, 0) && !s.load(Pairs::kPending, r) && s.load(0, r) == sizeof r);
    CHECK(s.saveUse(5) && s.loadUse() == 5);
    failOn = "get";
    CHECK(s.loadUse() >= Pairs::kTimers);
    failOn = "commit";
    CHECK(!s.saveUse(3));
    failOn = "";
    CHECK(s.loadUse() == 5);
    s.loadOwner(name);
    CHECK(!*name && s.saveOwner("Kim"));
    s.loadOwner(name);
    CHECK(!strcmp(name, "Kim"));
    failOn = "get";
    s.loadOwner(name);
    CHECK(!*name);
    failOn = "";
    CHECK(s.saveOwner("") && s.saveOwner(""));
    s.loadOwner(name);
    CHECK(!*name);
}

// The seed takes in every read, and has time for them.
static void seeds() {
    std::vector<Bytes> all;
    for (changed = -1; changed < (int)rng::kReads; ++changed) {
        reads = waited = 0;
        pairesp::seedRandom();
        CHECK(!running && reads == rng::kReads && waited >= 10000 && waited <= 50000 && rng::seeded());
        Bytes b(32);
        rng::fill(b.data(), b.size());
        for (const Bytes& o : all) CHECK(o != b);
        all.push_back(b);
    }
}

int main() {
    timer();
    station();
    seeds();
    printf("test_pair_store: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
