// /api/pair on the timer's own page (src/pair_api.cpp), what every page's POST
// goes through first and how an answer in chunks ends (src/web_handler.cpp),
// with ESP-IDF's web server replaced (http_stub.h) and stand-ins for the LoRa
// task.
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "http_stub.h"
#include "lora.h"
#include "pair_api.h"
#include "pair_esp.h"
#include "web_handler.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static bool running = true, wiped = false;
static lora::Paired shown;
static std::vector<lora::Pair> asked;
static const char* refused = nullptr;
namespace lora {
bool paired(Paired& out) { return running ? out = shown, true : false; }
const char* pairFromPage(Pair what) { return asked.push_back(what), refused; }
}
namespace pairesp { bool erased() { return wiped; } }

static httpd_req_t ask(httpd_method_t method, const std::string& body = "", const std::map<std::string, std::string>& headers = {}, const char* uri = "/api/pair") {
    httpd_req_t r;
    const httpd_uri_t& u = httpHandlers().at({uri, method});
    r.user_ctx = u.user_ctx;
    r.headers = headers, r.body = body, r.content_len = body.size();
    r.answer = u.handler(&r) == ESP_OK ? r.answer : "none";
    return r;
}

static void looks() {
    CHECK(ask(HTTP_GET).answer == "{\"ok\":true,\"state\":\"unpaired\",\"id\":\"00000000\",\"owner\":\"\",\"kept\":false,\"lent\":null,\"khz\":0,\"open_s\":0,"
                                  "\"look\":\"none\",\"row\":null,\"row_s\":0,\"made\":0,\"erased\":false}");
    shown.is = pairing::Keeper::Is::Damaged, shown.look = pairing::Keeper::Look::Row;
    shown.id = 0xA1B2C3D4, shown.khz = 2483200, shown.made = 4000000000u;
    shown.row = pairing::row(0x55);   // the longest name of a colour
    shown.lent = shown.kept = wiped = true;
    shown.openLeftMs = shown.rowLeftMs = 0xFFFFFFFF;
    memset(shown.owner, 'o', sizeof shown.owner - 1), memset(shown.borrower, 'b', sizeof shown.borrower - 1);
    const std::string all = ask(HTTP_GET).answer, name(pairing::kOwnerBytes, 'b');
    CHECK(all.find("\"lent\":{\"to\":\"" + name + "\"},") != std::string::npos);   // whole, with the longest of everything
    CHECK(all.find("\"row\":[\"yellow\",\"yellow\",\"yellow\",\"yellow\"]") != std::string::npos && all.substr(all.size() - 15) == ",\"erased\":true}");
    CHECK(ask(HTTP_GET).answered["Cache-Control"] == "no-store");
    running = false;
    CHECK(ask(HTTP_GET).status == "503 Service Unavailable");
    running = true;
}

static void acts() {
    using lora::Pair;
    const struct { const char* form; Pair what; } kAll[] = {{"do=open", Pair::Open}, {"do=close", Pair::Close}, {"do=keep", Pair::Keep}, {"do=remove", Pair::Remove}};
    for (const auto& a : kAll) {
        asked.clear();
        CHECK(ask(HTTP_POST, a.form).answer == "{\"ok\":true}" && asked.size() == 1 && asked[0] == a.what);
    }
    asked.clear();
    for (const std::string form : {"", "do=", "do=opens", "open", "do=remove&why=a-long-story-of-some-more-bytes"}) CHECK(ask(HTTP_POST, form).status == "400 Bad Request");
    CHECK(asked.empty());
    refused = "a round is on";
    httpd_req_t r = ask(HTTP_POST, "do=open");
    CHECK(r.status == "400 Bad Request" && r.answer == "{\"ok\":false,\"error\":\"a round is on\"}");
    refused = nullptr;
}

// A POST by another site's page is refused before its handler sees it, on
// whichever address of this server.
static void guarded() {
    webhandler::add(nullptr, "/other", HTTP_POST, [](httpd_req_t* r) { return httpd_resp_send(r, "done", HTTPD_RESP_USE_STRLEN); });
    using Headers = std::map<std::string, std::string>;
    const Headers kGood[] = {{}, {{"Host", "192.168.4.1"}}, {{"Host", "192.168.4.1"}, {"Origin", "http://192.168.4.1"}}, {{"Host", "c5-timer.local"}, {"Origin", "http://c5-timer.local"}}};
    const Headers kBad[] = {{{"Host", "192.168.4.1"}, {"Origin", "https://evil.example"}}, {{"Host", "evil.example"}, {"Origin", "http://evil.example"}},
                            {{"Origin", "http://192.168.4.1"}}, {{"Host", "192.168.4.1"}, {"Origin", "null"}},
                            {{"Host", "192.168.4.1"}, {"Origin", "http://" + std::string(200, 'a')}}, {{"Host", "192.168.4.1" + std::string(200, '1')}, {"Origin", "http://192.168.4.1"}}};
    asked.clear();
    for (const Headers& h : kGood) CHECK(ask(HTTP_POST, "do=open", h).status == "200 OK" && ask(HTTP_POST, "", h, "/other").answer == "done");
    CHECK(asked.size() == 4);
    for (const Headers& h : kBad) {
        CHECK(ask(HTTP_POST, "do=remove", h).status == "403 Forbidden" && ask(HTTP_POST, "", h, "/other").answer.find("another site") != std::string::npos);
        CHECK(ask(HTTP_GET, "", h).status == "200 OK");   // reading is the browser's to stop
    }
    CHECK(asked.size() == 4);
}

// Only the end of an answer is sent at once, and the caller hears if it failed.
static std::vector<std::pair<bool, int>> chunks;   // the last one?, TCP_NODELAY as it is sent
static int noDelay(int fd) {
    int on = -1;
    socklen_t n = sizeof on;
    return getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, &n) ? -1 : on != 0;
}
static void ends() {
    httpd_req_t r;
    r.fd = socket(AF_INET, SOCK_STREAM, 0);
    onChunk = [](httpd_req_t* q, const char* s) { return chunks.push_back({!s, noDelay(q->fd)}), ESP_OK; };
    for (int answers = 0; answers < 2; ++answers)
        CHECK(httpd_resp_send_chunk(&r, "part", 4) == ESP_OK && webhandler::end(&r) == ESP_OK && noDelay(r.fd) == 0);
    CHECK((chunks == decltype(chunks){{false, 0}, {true, 1}, {false, 0}, {true, 1}}) && r.answer == "partpart");
    onChunk = [](httpd_req_t*, const char*) { return ESP_FAIL; };
    CHECK(webhandler::end(&r) == ESP_FAIL);
    onChunk = nullptr;
    close(r.fd);
}

int main() {
    pairapi::registerHandlers(nullptr);
    looks();
    acts();
    guarded();
    ends();
    printf("test_pair_page: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
