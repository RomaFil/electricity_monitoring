// Pure logic of the network check (no Arduino here): which failures form one streak, when to run a
// round of checks, the JSON for the heartbeat body, and a minimal DNS question. Tested on the PC
// (tests/test_netdiag.py).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace netdiag {

// One round of checks. 1 = works, 0 = no answer, 2 = answered with an error (DNS only), -1 = not run.
struct Probe {
  int8_t web = -1;   // TCP to the router's own web page (gateway:80)
  int8_t rdns = -1;  // DNS question to the router (gateway:53)
  int8_t pdns = -1;  // DNS question to 1.1.1.1: the internet by IP address, UDP
  int8_t tcp1 = -1;  // TCP to 1.1.1.1:443
  int8_t tcp2 = -1;  // TCP to 8.8.8.8:443
  int8_t name = -1;  // the board's own resolver finds hc-ping.com (it may answer from its cache)
};

static const uint32_t STREAK_MIN = 2;  // one lost ping is noise
static const uint32_t PROBE_EVERY_MS = 5UL * 60 * 1000;
static const size_t ERR_MAX = 48;
static const size_t JSON_MAX = 512;  // enough for the largest possible report (checked by the test)

struct Streak {
  uint32_t fails = 0;  // failed heartbeats in a row
  uint32_t probes = 0;
  uint32_t startMs = 0, endMs = 0, probeMs = 0;
  Probe first, last;  // the first and the newest round of checks
  char err[ERR_MAX] = "";
};

struct Tracker {
  Probe base;  // one round right after the first good heartbeat: what "normal" looks like here
  bool haveBase = false;
  Streak cur;   // going on now
  Streak done;  // the last finished one, sent with every later heartbeat until the next one

  // Only printable ASCII, without quotes and backslashes: the text goes into JSON as it is, and a
  // broken body would lose uptime_s (the server would then take a lost link for a power cut).
  static void copyClean(char *to, const char *from) {
    size_t n = 0;
    for (; from && from[n] && n + 1 < ERR_MAX; n++) {
      unsigned char c = (unsigned char)from[n];
      to[n] = c == '"' ? '\'' : c == '\\' ? '/' : (c < 0x20 || c > 0x7e) ? '?' : (char)c;
    }
    to[n] = 0;
  }

  void result(bool ok, const char *error, uint32_t now) {
    if (ok) {
      if (cur.fails >= STREAK_MIN) {
        done = cur;
        done.endMs = now;
      }
      cur = Streak();
      return;
    }
    if (!cur.fails) cur.startMs = now;
    cur.fails++;
    copyClean(cur.err, error);
  }

  bool failureProbeDue(uint32_t now) const {
    return cur.fails >= STREAK_MIN && (!cur.probes || now - cur.probeMs >= PROBE_EVERY_MS);
  }

  void addFailureProbe(const Probe &p, uint32_t now) {
    if (!cur.probes) cur.first = p;
    cur.last = p;
    cur.probes++;
    cur.probeMs = now;
  }
};

inline int probeJson(char *out, size_t cap, const char *key, const Probe &p) {
  return snprintf(out, cap, "\"%s\":{\"web\":%d,\"rdns\":%d,\"pdns\":%d,\"tcp1\":%d,\"tcp2\":%d,\"name\":%d}", key,
                  p.web, p.rdns, p.pdns, p.tcp1, p.tcp2, p.name);
}

// Appends to out[0..cap); false = it did not fit (then nothing of the report is sent).
class Writer {
 public:
  Writer(char *out, size_t cap) : out_(out), cap_(cap) {}
  char *at() { return out_ + len_; }
  size_t room() const { return cap_ - len_; }
  bool took(int n) {
    if (n < 0 || (size_t)n >= room()) return false;
    len_ += n;
    return true;
  }

 private:
  char *out_;
  size_t cap_, len_ = 0;
};

// Fields to add inside the heartbeat JSON object, each with a leading comma:
//   ,"base":{...},"out":{"n":146,"s":2210,"ago":0,"err":"...","probes":8,"first":{...},"last":{...}}
// "out" is the streak going on now (so the first heartbeat that gets through carries it), else the last
// finished one; "ago" = seconds since it ended.
inline bool toJson(const Tracker &t, uint32_t now, char *out, size_t cap) {
  if (!cap) return false;
  out[0] = 0;
  Writer w(out, cap);
  bool ok = true;
  if (t.haveBase) {
    ok = w.took(snprintf(w.at(), w.room(), ",")) && w.took(probeJson(w.at(), w.room(), "base", t.base));
  }
  bool open = t.cur.fails >= STREAK_MIN;
  const Streak &s = open ? t.cur : t.done;
  if (ok && s.fails) {
    unsigned long secs = ((open ? now : s.endMs) - s.startMs) / 1000;
    unsigned long ago = open ? 0 : (now - s.endMs) / 1000;
    ok = w.took(snprintf(w.at(), w.room(), ",\"out\":{\"n\":%lu,\"s\":%lu,\"ago\":%lu,\"err\":\"%s\",\"probes\":%lu",
                         (unsigned long)s.fails, secs, ago, s.err, (unsigned long)s.probes));
    if (ok && s.probes)
      ok = w.took(snprintf(w.at(), w.room(), ",")) && w.took(probeJson(w.at(), w.room(), "first", s.first)) &&
           w.took(snprintf(w.at(), w.room(), ",")) && w.took(probeJson(w.at(), w.room(), "last", s.last));
    ok = ok && w.took(snprintf(w.at(), w.room(), "}"));
  }
  if (!ok) out[0] = 0;
  return ok;
}

// A DNS question "A record of host". Returns its length, 0 if it does not fit.
inline size_t dnsQuery(uint8_t *buf, size_t cap, uint16_t id, const char *host) {
  const uint8_t head[12] = {(uint8_t)(id >> 8), (uint8_t)id, 1, 0 /* recursion wanted */, 0, 1, 0, 0, 0, 0, 0, 0};
  size_t n = 0;
  if (cap < sizeof(head)) return 0;
  for (; n < sizeof(head); n++) buf[n] = head[n];
  while (*host) {
    size_t len = 0;
    while (host[len] && host[len] != '.') len++;
    if (!len || len > 63 || n + 1 + len > cap) return 0;
    buf[n++] = (uint8_t)len;
    for (size_t i = 0; i < len; i++) buf[n++] = (uint8_t)host[i];
    host += len;
    if (*host == '.') host++;
  }
  if (n + 5 > cap) return 0;
  const uint8_t tail[5] = {0, 0, 1 /* A */, 0, 1 /* IN */};
  for (uint8_t b : tail) buf[n++] = b;
  return n;
}

// -1 = not a reply to our question, otherwise the DNS result code (0 = no error).
inline int dnsReply(const uint8_t *buf, size_t len, uint16_t id) {
  if (len < 12 || buf[0] != (uint8_t)(id >> 8) || buf[1] != (uint8_t)id || !(buf[2] & 0x80)) return -1;
  return buf[3] & 0x0f;
}

}  // namespace netdiag
