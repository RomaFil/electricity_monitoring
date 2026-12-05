// Fake UDP for the host test: a DNS server that answers the question it was really sent.
#pragma once
#include <string.h>

#include "ESP8266WiFi.h"

class WiFiUDP {
 public:
  int begin(uint16_t) {
    openSockets++;
    open_ = true;
    return 1;
  }
  int beginPacket(const IPAddress &ip, uint16_t port) {
    to_ = ip;
    port_ = port;
    len_ = 0;
    return 1;
  }
  size_t write(const uint8_t *data, size_t n) {
    if (n > sizeof(sent_)) return 0;
    memcpy(sent_, data, n);
    return len_ = n;
  }
  int endPacket() {
    int mode = to_ == IPAddress(1, 1, 1, 1) ? net.publicDns : net.routerDns;
    // a reply: the same id, the "response" bit, the result code (2 = SERVFAIL)
    pending_ = port_ == 53 && len_ > 12 ? mode : 0;
    return 1;
  }
  int parsePacket() { return pending_ ? 12 : 0; }
  int read(uint8_t *out, size_t n) {
    uint8_t reply[12] = {sent_[0], sent_[1], 0x81, (uint8_t)(pending_ == 2 ? 0x82 : 0x80), 0, 1, 0, 1, 0, 0, 0, 0};
    if (n > sizeof(reply)) n = sizeof(reply);
    memcpy(out, reply, n);
    pending_ = 0;
    return (int)n;
  }
  IPAddress remoteIP() { return to_; }
  void stop() {
    if (open_) openSockets--, open_ = false;
  }

 private:
  IPAddress to_;
  uint16_t port_ = 0;
  uint8_t sent_[128] = {0};
  size_t len_ = 0;
  int pending_ = 0;
  bool open_ = false;
};
