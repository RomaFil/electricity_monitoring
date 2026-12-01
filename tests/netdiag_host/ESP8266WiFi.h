// A stand-in for the ESP8266 core, only what netdiag.cpp uses. Time is fake: waiting costs no real
// time, and `net` says which parts of the imagined network answer.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct Net {
  bool wifi = true;
  bool routerWeb = true;
  int routerDns = 1;  // 0 = silent, 1 = answers, 2 = answers with SERVFAIL
  int publicDns = 1;
  bool tcp1 = true, tcp2 = true, name = true;
};

extern Net net;
extern uint32_t fakeMs;
extern int openSockets;  // sockets not closed yet
extern int rounds;       // how many times the router's web page was tried = rounds of checks

inline uint32_t millis() { return fakeMs; }
inline void delay(uint32_t ms) { fakeMs += ms; }

struct IPAddress {
  uint32_t v = 0;
  IPAddress() {}
  IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) : v((uint32_t)a << 24 | b << 16 | c << 8 | d) {}
  bool operator==(const IPAddress &o) const { return v == o.v; }
};

static const int WL_CONNECTED = 3;

struct FakeWiFi {
  int status() { return net.wifi ? WL_CONNECTED : 6; }
  IPAddress gatewayIP() { return IPAddress(192, 168, 0, 1); }
  int hostByName(const char *, IPAddress &, uint32_t timeout) {
    if (!net.name) fakeMs += timeout;
    return net.name;
  }
};

struct FakeEsp {
  uint32_t seed = 12345;
  uint32_t random() { return seed = seed * 1103515245u + 12345u; }
  unsigned getFreeHeap() { return 30000; }
  unsigned getMaxFreeBlockSize() { return 28000; }
};

struct FakeSerial {
  template <typename... A>
  void printf(const char *, A...) {}
};

extern FakeWiFi WiFi;
extern FakeEsp ESP;
extern FakeSerial Serial;

class WiFiClient {
 public:
  void setTimeout(uint32_t ms) { timeout_ = ms; }
  int connect(const IPAddress &ip, uint16_t port) {
    bool ok = false;
    if (ip == IPAddress(192, 168, 0, 1) && port == 80) {
      rounds++;
      ok = net.routerWeb;
    } else if (ip == IPAddress(1, 1, 1, 1) && port == 443) {
      ok = net.tcp1;
    } else if (ip == IPAddress(8, 8, 8, 8) && port == 443) {
      ok = net.tcp2;
    }
    if (ok) openSockets++, open_ = true;
    else fakeMs += timeout_;
    return ok;
  }
  void abort() {
    if (open_) openSockets--, open_ = false;
  }

 private:
  uint32_t timeout_ = 5000;
  bool open_ = false;
};
