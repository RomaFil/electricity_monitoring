// Runs the real netdiag.cpp against an imagined network, the way heartbeat.cpp calls it, and prints
// the heartbeat bodies. Usage: netdiag_host <scenario> | netdiag_host limits | netdiag_host query
#include <stdlib.h>

#include <string>

#include "ESP8266WiFi.h"
#include "netdiag.h"
#include "netdiag_core.h"

Net net;
uint32_t fakeMs = 5000;
int openSockets = 0;
int rounds = 0;
FakeWiFi WiFi;
FakeEsp ESP;
FakeSerial Serial;

static uint32_t longestCallMs = 0;

// one pass of heartbeatLoop: the body is built before the result is known, the checks run after it
static void heartbeat(bool ok, const char *error, const char *label) {
  if (label)
    printf("%s {\"uptime_s\":%u,\"boot_count\":7%s,\"fw\":\"test\"}\n", label, fakeMs / 1000, netdiagJson());
  netdiagResult(ok, ok ? "" : error);
  uint32_t t0 = fakeMs;
  netdiagAfterHeartbeat(ok);
  if (fakeMs - t0 > longestCallMs) longestCallMs = fakeMs - t0;
}

static void fail(int times, const char *error) {
  for (int i = 0; i < times; i++) {
    fakeMs += 15000;
    heartbeat(false, error, nullptr);
  }
}

static int limits() {
  using namespace netdiag;
  Tracker t;
  t.haveBase = true;
  Probe worst;  // all -1: the longest numbers
  t.base = worst;
  std::string longError(200, 'x');
  t.cur.fails = 0xffffffffu - 1;
  t.cur.startMs = 0;
  t.result(false, longError.c_str(), 0);
  t.cur.probes = 0xffffffffu;
  t.cur.first = t.cur.last = worst;
  char out[JSON_MAX];
  bool fits = toJson(t, 0xffffffffu, out, sizeof(out));
  printf("WORST {\"uptime_s\":1%s}\n", out);
  char tiny[64] = "junk";
  bool cut = toJson(t, 0, tiny, sizeof(tiny));  // first: the order of printf arguments is not defined
  printf("TINY fits=%d len=%zu\n", cut, std::string(tiny).size());
  // millis() wraps every 49 days: a streak across the wrap keeps its real length
  Tracker w;
  w.result(false, "e", 0xffffffffu - 10000);
  w.result(false, "e", 5000);
  w.result(true, "", 20000);
  toJson(w, 80000, out, sizeof(out));
  printf("WRAP {\"uptime_s\":1%s}\n", out);
  return fits ? 0 : 1;
}

static int query() {
  uint8_t q[64];
  size_t n = netdiag::dnsQuery(q, sizeof(q), 0xBEEF, "hc-ping.com");
  for (size_t i = 0; i < n; i++) printf("%02x", q[i]);
  printf("\n");
  return 0;
}

int main(int argc, char **argv) {
  std::string s = argc > 1 ? argv[1] : "";
  if (s == "limits") return limits();
  if (s == "query") return query();

  heartbeat(true, "", "START");  // the first good heartbeat of a start: the baseline round runs after it
  fakeMs += 60000;
  heartbeat(true, "", "HEALTHY");
  int roundsHealthy = rounds;

  const char *error = "connection failed";
  int times = 40;  // 10 minutes of 15 s retries
  if (s == "wan_down") {
    net.publicDns = 0, net.tcp1 = net.tcp2 = net.name = false;
    net.routerDns = 2;
  } else if (s == "router_hung") {
    net.routerWeb = false, net.routerDns = net.publicDns = 0, net.tcp1 = net.tcp2 = net.name = false;
  } else if (s == "router_dns") {
    net.routerDns = 0, net.name = false;
    error = "DNS \"failed\" \\ \xd0\xbf\xd0\xbe\xd0\xbc\n";  // quotes, a backslash, Cyrillic, a newline
  } else if (s == "only_server") {
    error = "read Timeout / TLS: Unknown error code.";
  } else if (s == "one_lost") {
    times = 1;
  } else if (s == "wifi_lost") {
    net.wifi = false;  // no rounds without Wi-Fi: there is nothing to ask
  } else {
    fprintf(stderr, "unknown scenario\n");
    return 2;
  }
  fail(times, error);
  int roundsFailing = rounds - roundsHealthy;
  net = Net();
  fakeMs += 15000;
  heartbeat(true, "", "RECOVERY");  // the first heartbeat that gets through: the one the server reads
  fakeMs += 60000;
  heartbeat(true, "", "LATER");
  fakeMs += 60000;
  heartbeat(false, "one more lost", nullptr);
  heartbeat(true, "", "AFTER_NOISE");
  printf("STATS rounds_healthy=%d rounds_failing=%d longest_ms=%u open_sockets=%d\n", roundsHealthy, roundsFailing,
         longestCallMs, openSockets);
  return 0;
}
