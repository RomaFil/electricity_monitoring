#include "netdiag.h"

#include <ESP8266WiFi.h>
#include <WiFiUdp.h>

#include "netdiag_core.h"

static const char *PROBE_HOST = "hc-ping.com";  // the name the heartbeat itself needs
static const uint32_t DNS_WAIT_MS = 1500;
static const uint32_t TCP_WAIT_MS = 2000;
static const uint32_t NAME_WAIT_MS = 3000;

static netdiag::Tracker tracker;

static int8_t askDns(const IPAddress &server) {
  WiFiUDP udp;
  if (!udp.begin(49152 + ESP.random() % 16000)) return -1;
  uint8_t q[64];
  uint16_t id = (uint16_t)ESP.random();
  size_t n = netdiag::dnsQuery(q, sizeof(q), id, PROBE_HOST);
  int8_t res = 0;
  if (udp.beginPacket(server, 53) && udp.write(q, n) == n && udp.endPacket()) {
    for (uint32_t t0 = millis(); !res && millis() - t0 < DNS_WAIT_MS; delay(10)) {
      if (udp.parsePacket() <= 0) continue;
      uint8_t head[12];
      int got = udp.read(head, sizeof(head));
      int code = got > 0 && udp.remoteIP() == server ? netdiag::dnsReply(head, got, id) : -1;
      if (code >= 0) res = code == 0 ? 1 : 2;
    }
  }
  udp.stop();
  return res;
}

static int8_t openTcp(const IPAddress &ip, uint16_t port) {
  WiFiClient c;
  c.setTimeout(TCP_WAIT_MS);
  bool ok = c.connect(ip, port);
  c.abort();  // drop it at once: a polite close would keep memory busy, and HTTPS needs one big block
  return ok ? 1 : 0;
}

static netdiag::Probe runRound() {
  netdiag::Probe p;
  IPAddress router = WiFi.gatewayIP();
  p.web = openTcp(router, 80);
  p.rdns = askDns(router);
  p.pdns = askDns(IPAddress(1, 1, 1, 1));
  p.tcp1 = openTcp(IPAddress(1, 1, 1, 1), 443);
  p.tcp2 = openTcp(IPAddress(8, 8, 8, 8), 443);
  IPAddress found;
  p.name = WiFi.hostByName(PROBE_HOST, found, NAME_WAIT_MS) ? 1 : 0;
  Serial.printf("netdiag: web %d rdns %d pdns %d tcp %d %d name %d, heap %u, block %u\n", p.web, p.rdns, p.pdns,
                p.tcp1, p.tcp2, p.name, ESP.getFreeHeap(), ESP.getMaxFreeBlockSize());
  return p;
}

void netdiagResult(bool ok, const char *error) { tracker.result(ok, error, millis()); }

void netdiagAfterHeartbeat(bool ok) {
  if (ok) {
    if (tracker.haveBase) return;
    tracker.base = runRound();
    tracker.haveBase = true;
    return;
  }
  if (WiFi.status() != WL_CONNECTED || !tracker.failureProbeDue(millis())) return;
  netdiag::Probe p = runRound();
  tracker.addFailureProbe(p, millis());
}

const char *netdiagJson() {
  static char json[netdiag::JSON_MAX];  // static: the stack of the ESP8266 is small
  netdiag::toJson(tracker, millis(), json, sizeof(json));
  return json;
}
