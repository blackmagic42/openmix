// Portable guest requests and QR goldens; the HTTP tests only use loopback.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "om_test.h"
#include "phone/phone.h"
#include "phone/qr.h"
#include "phone/requests.h"
#include "sys/net.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <condition_variable>
#include <mutex>
#endif

using namespace omapp;

namespace {

om::json::Value voteBody(const std::string& name, const std::string& url = {}, const std::string& art = {}) {
  om::json::Value body = om::json::Value::object();
  body.set("name", om::json::Value::string(name));
  body.set("bpm", om::json::Value::number(128.04));
  if (!url.empty()) body.set("url", om::json::Value::string(url));
  if (!art.empty()) body.set("art", om::json::Value::string(art));
  return body;
}

bool hasVote(const GuestSnapshot& snapshot, const std::string& name) {
  return std::any_of(snapshot.votes.begin(), snapshot.votes.end(), [&](const GuestVote& vote) { return vote.name == name; });
}

#ifdef _WIN32
struct Client {
  SOCKET socket = INVALID_SOCKET;

  Client() {
    WSADATA data{};
    OM_CHECK(WSAStartup(MAKEWORD(2, 2), &data) == 0);
  }
  ~Client() {
    if (socket != INVALID_SOCKET) closesocket(socket);
    WSACleanup();
  }
  void connect(uint16_t port) {
    socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    OM_CHECK(socket != INVALID_SOCKET);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    OM_CHECK(inet_pton(AF_INET, "127.0.0.1", &address.sin_addr) == 1);
    OM_CHECK(::connect(socket, reinterpret_cast<const sockaddr*>(&address), static_cast<int>(sizeof address)) == 0);
    DWORD timeout = 2500;
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), static_cast<int>(sizeof timeout));
  }
  void close() {
    if (socket != INVALID_SOCKET) closesocket(socket);
    socket = INVALID_SOCKET;
  }
  void send(std::string_view text) {
    size_t at = 0;
    while (at < text.size()) {
      const int n = ::send(socket, text.data() + at, static_cast<int>(text.size() - at), 0);
      OM_CHECK(n > 0);
      at += static_cast<size_t>(n);
    }
  }
  std::string read() {
    char bytes[8192];
    const int n = recv(socket, bytes, static_cast<int>(sizeof bytes), 0);
    return n > 0 ? std::string(bytes, static_cast<size_t>(n)) : std::string();
  }
};

struct ServerBench {
  sys::HttpServer server;
  std::mutex mutex;
  std::condition_variable readyCv;
  bool ready = false;
  uint16_t port = 0;
  std::string error;
  sys::HttpReply late;
  std::mutex lateMutex;

  ServerBench() {
    server.start(0, true, [this](const sys::HttpRequest& request, sys::HttpReply reply) {
      if (request.path == "/late") {
        std::lock_guard lock(lateMutex);
        late = std::move(reply);
        return;
      }
      sys::HttpResponse out;
      out.contentType = "text/plain";
      out.body = request.path + "|" + request.body;
      reply(std::move(out));
    }, [&](uint16_t p, const std::string& e) {
      std::lock_guard lock(mutex);
      port = p;
      error = e;
      ready = true;
      readyCv.notify_all();
    }, [](std::string_view, std::string_view target) -> size_t { return target == "/small" ? 4 : 64 * 1024; });
    std::unique_lock lock(mutex);
    OM_CHECK(readyCv.wait_for(lock, std::chrono::seconds(5), [&] { return ready; }));
    OM_CHECK(error.empty());
    OM_CHECK(port != 0);
  }
  ~ServerBench() { server.stop(); }
};

std::string untilSize(Client& client, size_t size) {
  std::string out;
  for (int i = 0; i < 20 && out.size() < size; i++) {
    const std::string part = client.read();
    if (part.empty()) break;
    out += part;
  }
  return out;
}
#endif

}  // namespace

OM_TEST(qr_reference_matrices) {
  const std::filesystem::path path = std::filesystem::path(__FILE__).parent_path().parent_path() / "build" / "kimi" / "qr-reference.txt";
  std::ifstream input(path, std::ios::binary);
  OM_CHECK(input.good());
  std::string line, text;
  int references = 0;
  while (std::getline(input, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("text: ", 0) == 0) {
      text = line.substr(6);
    } else if (line.rfind("version: ", 0) == 0) {
      int version = 0, size = 0, mask = 0;
      OM_CHECK(std::sscanf(line.c_str(), "version: %d size: %d mask: %d", &version, &size, &mask) == 3);
      const auto qr = qrEncode(text, mask);
      OM_CHECK(qr.has_value());
      OM_CHECK(qr->version == version);
      OM_CHECK(qr->size == size);
      OM_CHECK(qr->mask == mask);
      for (int y = 0; y < size; y++) {
        OM_CHECK(std::getline(input, line));
        if (!line.empty() && line.back() == '\r') line.pop_back();
        OM_CHECK(static_cast<int>(line.size()) == size);
        for (int x = 0; x < size; x++) OM_CHECK(qr->dark(x, y) == (line[static_cast<size_t>(x)] == '1'));
      }
      references++;
    }
  }
  OM_CHECK(references == 5);
  OM_CHECK(!qrEncode(std::string(214, 'x')).has_value());
  OM_CHECK(!qrEncode("x", 8).has_value());
}

OM_TEST(requests_votes_once_and_messages) {
  Requests requests("party-one");
  OM_CHECK(requests.record(voteBody("Track"), "phone", false, 1000));
  OM_CHECK(!requests.record(voteBody("Track"), "phone", false, 1001));
  OM_CHECK(requests.record(voteBody("Track"), "other", false, 1002));
  OM_CHECK(requests.record(voteBody("Track"), "phone", true, 1003));  // local bots are not deduplicated
  GuestSnapshot snapshot = requests.snapshot();
  OM_CHECK(snapshot.votes.size() == 1 && snapshot.votes[0].votes == 3);
  OM_CHECK(snapshot.votes[0].bpm == 128);
  OM_CHECK(requests.record(voteBody("Track"), "phone", false, 1000 + 600000));

  om::json::Value message = om::json::Value::object();
  message.set("msg", om::json::Value::string("  Hello DJ  "));
  OM_CHECK(requests.record(message, "phone", false, 2000));
  for (int i = 0; i < 30; i++) {
    message.set("msg", om::json::Value::string("message " + std::to_string(i)));
    OM_CHECK(requests.record(message, "phone", false, 2001 + i));
  }
  snapshot = requests.snapshot();
  OM_CHECK(snapshot.msgs.size() == 25);
  OM_CHECK(snapshot.msgs.front().msg == "message 5");
  OM_CHECK(snapshot.msgs.back().msg == "message 29");
  OM_CHECK(Requests::utf8Prefix("123\xc3\xa9", 4) == "123");
  OM_CHECK(Requests::utf8Prefix("123\xc3\xa9", 5) == "123\xc3\xa9");
}

OM_TEST(requests_links_first_wins_and_eviction) {
  const std::string page = "https://soundcloud.com/artist/track";
  const std::string art = "https://i1.sndcdn.com/artworks-0001-large.jpg";
  Requests requests("party");
  OM_CHECK(requests.record(voteBody("Linked", page, art), "one", false, 0));
  OM_CHECK(requests.record(voteBody("Linked", "https://m.soundcloud.com/other/track", "https://i2.sndcdn.com/other.jpg"), "two", false, 0));
  GuestSnapshot snapshot = requests.snapshot();
  OM_CHECK(snapshot.votes[0].url == page && snapshot.votes[0].art == art);
  OM_CHECK(Requests::trackLink(" HTTPS://ON.SOUNDCLOUD.COM/a "));
  OM_CHECK(Requests::trackLink("https://soundcloud.com/"));
  OM_CHECK(!Requests::trackLink("http://soundcloud.com/a"));
  OM_CHECK(!Requests::trackLink("https://soundcloud.com.evil.test/a"));
  OM_CHECK(!Requests::trackLink("https://evil.test/a"));
  OM_CHECK(!Requests::trackLink("https://soundcloud.com/a b"));
  OM_CHECK(Requests::artworkLink(art));
  OM_CHECK(!Requests::artworkLink("https://.sndcdn.com/a"));
  OM_CHECK(!Requests::artworkLink("https://sndcdn.com/"));

  for (int i = 0; i < 3; i++) OM_CHECK(requests.record(voteBody("Popular"), "local", true, i));
  for (int i = 0; i < 498; i++) OM_CHECK(requests.record(voteBody("One off " + std::to_string(i)), "local", true, 10 + i));
  OM_CHECK(requests.record(voteBody("New arrival"), "local", true, 1000));
  OM_CHECK(requests.record(voteBody("New arrival"), "local", true, 1001));
  snapshot = requests.snapshot();
  OM_CHECK(hasVote(snapshot, "Popular"));
  OM_CHECK(hasVote(snapshot, "New arrival"));
  OM_CHECK(!hasVote(snapshot, "One off 0"));
}

OM_TEST(requests_limits_cache_sweep_and_clear) {
  Requests requests("first");
  for (int i = 0; i < 10; i++) OM_CHECK(requests.takeVote("phone", 0));
  OM_CHECK(!requests.takeVote("phone", 0));
  OM_CHECK(requests.takeVote("phone", 1000));
  for (int i = 0; i < 6; i++) OM_CHECK(requests.takeSearch("phone", 0));
  OM_CHECK(!requests.takeSearch("phone", 0));
  OM_CHECK(requests.takeSearch("phone", 2000));

  om::json::Value cached = om::json::Value::object();
  cached.set("ok", om::json::Value::boolean(true));
  requests.cacheSearch("query", cached, 10000);
  om::json::Value out;
  OM_CHECK(requests.cachedSearch("query", 10001, out));
  OM_CHECK(!requests.cachedSearch("query", 70000, out));
  requests.sweep(700000);
  OM_CHECK(requests.takeVote("phone", 700000));

  OM_CHECK(requests.record(voteBody("Track"), "phone", false, 700001));
  const std::string oldParty = requests.party();
  requests.clear();
  OM_CHECK(requests.party() != oldParty);
  OM_CHECK(requests.count() == 0);
  OM_CHECK(requests.snapshot().votes.empty() && requests.snapshot().msgs.empty());
  OM_CHECK(requests.record(voteBody("Track"), "phone", false, 700002));
}

OM_TEST(phone_host_and_origin_checks) {
  OM_CHECK(phoneHostOk("127.0.0.1:8722", false, "studio"));
  OM_CHECK(phoneHostOk("192.168.1.20", false, "studio"));
  OM_CHECK(phoneHostOk("[::1]:8722", true, "studio"));
  OM_CHECK(phoneHostOk("localhost:8722", false, "studio"));
  OM_CHECK(phoneHostOk("STUDIO.:8722", false, "studio"));
  OM_CHECK(phoneHostOk("studio.local:8722", false, "studio"));
  OM_CHECK(phoneHostOk({}, true, "studio"));
  OM_CHECK(!phoneHostOk({}, false, "studio"));
  OM_CHECK(!phoneHostOk("evil.test:8722", true, "studio"));
  OM_CHECK(!phoneHostOk("studio.evil.test:8722", true, "studio"));
  OM_CHECK(!phoneHostOk("[::1", true, "studio"));
  OM_CHECK(!phoneHostOk("127.0.0.1:bad", true, "studio"));
  OM_CHECK(phoneOriginOk("127.0.0.1:8722", {}, false));
  OM_CHECK(phoneOriginOk("127.0.0.1:8722", "HTTP://127.0.0.1:8722", true));
  OM_CHECK(!phoneOriginOk("127.0.0.1:8722", "http://evil.test", true));
  OM_CHECK(!phoneOriginOk("127.0.0.1:8722", "https://127.0.0.1:8722", true));
}

#ifdef _WIN32
OM_TEST(http_keep_alive_pipeline_and_pieces) {
  ServerBench bench;
  Client client;
  client.connect(bench.port);
  client.send("GET /one HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\nGET /two HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
  std::string out = untilSize(client, 220);
  OM_CHECK(out.find("/one|") != std::string::npos);
  OM_CHECK(out.find("/two|") != std::string::npos);
  OM_CHECK(out.find("Connection: keep-alive") != std::string::npos);

  client.send("POST /pieces HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 11\r\n\r\nhel");
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  client.send("lo world");
  out = untilSize(client, 100);
  OM_CHECK(out.find("/pieces|hello world") != std::string::npos);
}

OM_TEST(http_body_refused_from_head_and_late_answers) {
  ServerBench bench;
  Client large;
  large.connect(bench.port);
  large.send("POST /small HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 5\r\n\r\n");
  const std::string refused = untilSize(large, 100);
  OM_CHECK(refused.find("413") != std::string::npos);

  Client client;
  client.connect(bench.port);
  client.send("GET /late HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
  sys::HttpReply reply;
  for (int i = 0; i < 100; i++) {
    {
      std::lock_guard lock(bench.lateMutex);
      reply = bench.late;
    }
    if (reply) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  OM_CHECK(static_cast<bool>(reply));
  std::thread answer([reply] {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    sys::HttpResponse out;
    out.contentType = "text/plain";
    out.body = "late answer";
    reply(std::move(out));
  });
  const std::string out = untilSize(client, 100);
  answer.join();
  OM_CHECK(out.find("200") != std::string::npos && out.find("late answer") != std::string::npos);

  // A reply whose phone went away is harmless and does not answer another request.
  sys::HttpReply gone;
  {
    std::lock_guard lock(bench.lateMutex);
    bench.late = {};
  }
  client.send("GET /late HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
  for (int i = 0; i < 100 && !gone; i++) {
    {
      std::lock_guard lock(bench.lateMutex);
      gone = bench.late;
    }
    if (!gone) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  OM_CHECK(static_cast<bool>(gone));
  client.close();
  sys::HttpResponse dropped;
  dropped.body = "gone";
  gone(std::move(dropped));
}
#endif
