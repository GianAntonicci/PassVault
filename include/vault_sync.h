#ifndef VAULT_SYNC_H
#define VAULT_SYNC_H

#include <WiFi.h>
#include <mbedtls/gcm.h>
#include <mbedtls/ecjpake.h>
#include <mbedtls/hkdf.h>
#include "vault_sync_data.h"

constexpr uint16_t SYNC_PORT = 43821;
constexpr unsigned long SYNC_SESSION_MS = 120000;
constexpr unsigned long SYNC_IO_MS = 15000;
constexpr unsigned long SYNC_WAIT_MS = 60000;
constexpr uint8_t SYNC_VERSION = 2;
constexpr size_t SYNC_HEADER_SIZE = 36;
constexpr size_t SYNC_PACKET_SIZE = SYNC_HEADER_SIZE + SYNC_DATA_SIZE;
constexpr size_t SYNC_FRAME_MAX = 640;
constexpr size_t SYNC_TAG_SIZE = 32;
const uint8_t SYNC_MAGIC[8] = {'P','V','S','Y','N','C',0,SYNC_VERSION};
const char SYNC_KEY_INFO[] = "PassVault sync v2 keys";
const char SYNC_CLIENT_LABEL[] = "PassVault sync v2 client";
const char SYNC_SERVER_LABEL[] = "PassVault sync v2 server";

enum SyncPhase { SYNC_OFF, SYNC_CHOOSE, SYNC_SCANNING, SYNC_SELECT, SYNC_CODE,
                 SYNC_AP_WAIT, SYNC_CONNECTING, SYNC_HANDSHAKE, SYNC_WAIT_CONFIRM,
                 SYNC_RECEIVING, SYNC_SENDING, SYNC_REPLY_DRAIN, SYNC_ACK, SYNC_FINISHED, SYNC_FAILED };
SyncPhase syncPhase = SYNC_OFF;
WiFiServer syncServer(SYNC_PORT);
WiFiClient syncClient;
char syncCode[13] = "";
char syncSsid[33] = "";
char syncNetworks[6][33] = {};
uint8_t syncNetworkCount = 0;
uint8_t syncNetworkIndex = 0;
uint8_t syncChallenge[16] = {};
uint8_t* syncPacket = nullptr;
uint8_t syncAck[35] = {};
uint8_t syncFrame[SYNC_FRAME_MAX] = {};
uint8_t syncKeys[96] = {};
size_t syncFrameLen = 0;
size_t syncOffset = 0;
unsigned long syncStarted = 0, syncProgress = 0;
int syncAdded = 0, syncSkipped = 0;
bool syncSender = false;
const char* syncMessage = "";
const char* syncDetail = "";
mbedtls_ecjpake_context syncJpake;
bool syncJpakeReady = false;

int syncRandom(void*, unsigned char* out, size_t length) {
  secureRandom(out, length);
  return 0;
}

void syncJpakeFree() {
  if (syncJpakeReady) mbedtls_ecjpake_free(&syncJpake);
  syncJpakeReady = false;
}

bool syncJpakeBegin(bool server) {
  syncJpakeFree();
  mbedtls_ecjpake_init(&syncJpake);
  syncJpakeReady = true;
  return mbedtls_ecjpake_setup(&syncJpake, server ? MBEDTLS_ECJPAKE_SERVER : MBEDTLS_ECJPAKE_CLIENT,
                               MBEDTLS_MD_SHA256, MBEDTLS_ECP_DP_SECP256R1,
                               (const unsigned char*)syncCode, 12) == 0;
}

bool syncDeriveKeys() {
  uint8_t secret[32];
  size_t length = 0;
  int r = mbedtls_ecjpake_derive_secret(&syncJpake, secret, sizeof(secret), &length, syncRandom, nullptr);
  if (!r && length != sizeof(secret)) r = -1;
  if (!r) r = mbedtls_hkdf(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), syncChallenge, sizeof(syncChallenge),
                           secret, sizeof(secret), (const uint8_t*)SYNC_KEY_INFO, sizeof(SYNC_KEY_INFO) - 1,
                           syncKeys, sizeof(syncKeys));
  mbedtls_platform_zeroize(secret, sizeof(secret));
  syncJpakeFree();
  return r == 0;
}

bool syncConfirmTag(bool server, uint8_t* out) {
  const char* label = server ? SYNC_SERVER_LABEL : SYNC_CLIENT_LABEL;
  return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), syncKeys + 64, 32,
                         (const uint8_t*)label, strlen(label), out) == 0;
}

void syncPut16(uint8_t* p, size_t value) {
  p[0] = value >> 8;
  p[1] = value & 0xff;
}

size_t syncGet16(const uint8_t* p) {
  return (size_t)p[0] << 8 | p[1];
}

void syncWipePacket() {
  if (syncPacket) {
    mbedtls_platform_zeroize(syncPacket, SYNC_PACKET_SIZE);
    free(syncPacket);
    syncPacket = nullptr;
  }
}

void syncRadioOff() {
  syncClient.stop();
  syncServer.end();
  WiFi.scanDelete();
  WiFi.disconnect(false, false);
  WiFi.softAPdisconnect(false);
  WiFi.mode(WIFI_OFF);
  syncWipePacket();
  syncJpakeFree();
  mbedtls_platform_zeroize(syncCode, sizeof(syncCode));
  mbedtls_platform_zeroize(syncChallenge, sizeof(syncChallenge));
  mbedtls_platform_zeroize(syncFrame, sizeof(syncFrame));
  mbedtls_platform_zeroize(syncKeys, sizeof(syncKeys));
  syncFrameLen = 0;
}

void syncStop() {
  syncRadioOff();
  memset(syncNetworks, 0, sizeof(syncNetworks));
  memset(syncSsid, 0, sizeof(syncSsid));
  syncNetworkCount = 0;
  syncAdded = syncSkipped = 0;
  memset(syncAck, 0, sizeof(syncAck));
  syncDetail = "";
  syncPhase = SYNC_OFF;
}

void syncFinish(bool ok, const char* message, const char* detail = "") {
  syncRadioOff();
  syncMessage = message;
  syncDetail = detail;
  syncPhase = ok ? SYNC_FINISHED : SYNC_FAILED;
}

void syncVersionMismatch() {
  syncFinish(false, tr(TXT_SYNC_VERSION), tr(TXT_SYNC_UPDATE_BOTH));
}

bool syncAllocate() {
  syncWipePacket();
  syncPacket = (uint8_t*)calloc(1, SYNC_PACKET_SIZE);
  if (!syncPacket) { syncFinish(false, tr(TXT_SYNC_NO_MEMORY)); return false; }
  syncOffset = 0;
  return true;
}

int syncReadFrame(bool magic) {
  size_t head = magic ? sizeof(SYNC_MAGIC) + 2 : 2;
  while (syncClient.available()) {
    size_t need = syncFrameLen < head ? head : head + syncGet16(syncFrame + head - 2);
    if (need > SYNC_FRAME_MAX) return -2;
    if (syncFrameLen >= need) break;
    int n = syncClient.read(syncFrame + syncFrameLen, need - syncFrameLen);
    if (n <= 0) break;
    syncFrameLen += n;
    syncProgress = millis();
    if (magic && syncFrameLen >= sizeof(SYNC_MAGIC) && memcmp(syncFrame, SYNC_MAGIC, sizeof(SYNC_MAGIC)))
      return -1;
  }
  if (syncFrameLen < head) return 0;
  size_t need = head + syncGet16(syncFrame + head - 2);
  if (need > SYNC_FRAME_MAX) return -2;
  return syncFrameLen == need ? 1 : 0;
}

bool syncReadExact(size_t length) {
  if (syncFrameLen < length && syncClient.available()) {
    int n = syncClient.read(syncFrame + syncFrameLen, length - syncFrameLen);
    if (n > 0) { syncFrameLen += n; syncProgress = millis(); }
  }
  return syncFrameLen == length;
}

bool syncCrypt(bool encrypt) {
  uint8_t aad[sizeof(SYNC_MAGIC) + sizeof(syncChallenge)];
  memcpy(aad, SYNC_MAGIC, sizeof(SYNC_MAGIC));
  memcpy(aad + sizeof(SYNC_MAGIC), syncChallenge, sizeof(syncChallenge));
  mbedtls_gcm_context ctx;
  mbedtls_gcm_init(&ctx);
  int r = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, syncKeys, 256);
  uint8_t* body = syncPacket + SYNC_HEADER_SIZE;
  uint8_t* output = (uint8_t*)malloc(SYNC_DATA_SIZE);
  if (!output) r = -1;
  if (!r && encrypt)
    r = mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, SYNC_DATA_SIZE,
        syncPacket + 8, 12, aad, sizeof(aad), body, output, 16, syncPacket + 20);
  else if (!r)
    r = mbedtls_gcm_auth_decrypt(&ctx, SYNC_DATA_SIZE, syncPacket + 8, 12,
        aad, sizeof(aad), syncPacket + 20, 16, body, output);
  if (!r) memcpy(body, output, SYNC_DATA_SIZE);
  if (output) { mbedtls_platform_zeroize(output, SYNC_DATA_SIZE); free(output); }
  mbedtls_gcm_free(&ctx);
  return r == 0;
}

bool syncReceipt(bool verify) {
  uint8_t mac[32], message[35];
  memcpy(message, syncChallenge, 16);
  memcpy(message + 16, syncPacket + 20, 16);
  memcpy(message + 32, syncAck, 3);
  int r = mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
      syncKeys + 32, 32, message, sizeof(message), mac);
  bool ok = !r && (!verify || ctEqual(mac, syncAck + 3, 32));
  if (!r && !verify) memcpy(syncAck + 3, mac, 32);
  mbedtls_platform_zeroize(mac, sizeof(mac));
  return ok;
}

void syncStartSender() {
  syncStop();
  syncSender = true;
  syncStarted = syncProgress = millis();
  for (int i = 0; i < 12; i++) syncCode[i] = '0' + secureRandomBelow(10);
  snprintf(syncSsid, sizeof(syncSsid), "PassVault-Sync-%06lX", (unsigned long)secureRandomBelow(0x1000000));
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  if (!WiFi.softAP(syncSsid, syncCode, 1, 0, 1, false, WIFI_AUTH_WPA2_WPA3_PSK) &&
      !WiFi.softAP(syncSsid, syncCode, 1, 0, 1)) {
    syncFinish(false, tr(TXT_SYNC_AP_FAILED)); return;
  }
  syncServer.begin();
  syncPhase = SYNC_AP_WAIT;
}

void syncStartScan() {
  syncStop();
  syncSender = false;
  syncStarted = syncProgress = millis();
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  int r = WiFi.scanNetworks(true);
  if (r == WIFI_SCAN_FAILED) { syncFinish(false, tr(TXT_SYNC_SCAN_FAILED)); return; }
  syncPhase = SYNC_SCANNING;
}

void syncConnect() {
  if (strlen(syncCode) != 12) return;
  if (!syncAllocate()) return;
  syncSender = false;
  secureRandom(syncChallenge, sizeof(syncChallenge));
  WiFi.begin(syncSsid, syncCode);
  syncProgress = millis();
  syncPhase = SYNC_CONNECTING;
}

void syncConfirmSend() {
  if (syncPhase != SYNC_WAIT_CONFIRM) return;
  if (!syncClient.connected()) { syncFinish(false, tr(TXT_SYNC_DESTINATION_LOST)); return; }
  if (!syncAllocate()) return;
  memcpy(syncPacket, SYNC_MAGIC, sizeof(SYNC_MAGIC));
  secureRandom(syncPacket + 8, 12);
  if (!syncEncode(syncPacket + SYNC_HEADER_SIZE) || !syncValidData(syncPacket + SYNC_HEADER_SIZE, SYNC_DATA_SIZE) || !syncCrypt(true)) {
    syncFinish(false, tr(TXT_SYNC_ENCRYPT_FAILED)); return;
  }
  syncProgress = millis();
  syncPhase = SYNC_SENDING;
}

bool syncSendHello() {
  size_t length = 0;
  memcpy(syncFrame, SYNC_MAGIC, sizeof(SYNC_MAGIC));
  memcpy(syncFrame + 10, syncChallenge, sizeof(syncChallenge));
  bool ok = syncJpakeBegin(false) &&
            mbedtls_ecjpake_write_round_one(&syncJpake, syncFrame + 26, SYNC_FRAME_MAX - 26,
                                            &length, syncRandom, nullptr) == 0;
  syncPut16(syncFrame + 8, sizeof(syncChallenge) + length);
  ok = ok && syncClient.write(syncFrame, 26 + length) == 26 + length;
  syncFrameLen = 0;
  return ok;
}

bool syncAnswerHello() {
  size_t length = syncGet16(syncFrame + 8);
  if (length <= sizeof(syncChallenge)) return false;
  memcpy(syncChallenge, syncFrame + 10, sizeof(syncChallenge));
  if (!syncJpakeBegin(true) ||
      mbedtls_ecjpake_read_round_one(&syncJpake, syncFrame + 26, length - sizeof(syncChallenge)) != 0)
    return false;
  size_t round1 = 0, round2 = 0;
  if (mbedtls_ecjpake_write_round_one(&syncJpake, syncFrame + 12, SYNC_FRAME_MAX - 12,
                                      &round1, syncRandom, nullptr) != 0 ||
      mbedtls_ecjpake_write_round_two(&syncJpake, syncFrame + 12 + round1, SYNC_FRAME_MAX - 12 - round1,
                                      &round2, syncRandom, nullptr) != 0)
    return false;
  memcpy(syncFrame, SYNC_MAGIC, sizeof(SYNC_MAGIC));
  syncPut16(syncFrame + 8, 2 + round1 + round2);
  syncPut16(syncFrame + 10, round1);
  size_t total = 12 + round1 + round2;
  bool ok = syncClient.write(syncFrame, total) == total;
  syncFrameLen = 0;
  return ok;
}

bool syncVerifyClient() {
  size_t length = syncGet16(syncFrame);
  if (length <= SYNC_TAG_SIZE) return false;
  uint8_t tag[SYNC_TAG_SIZE];
  bool ok = mbedtls_ecjpake_read_round_two(&syncJpake, syncFrame + 2, length - SYNC_TAG_SIZE) == 0 &&
            syncDeriveKeys() && syncConfirmTag(false, tag) &&
            ctEqual(tag, syncFrame + 2 + length - SYNC_TAG_SIZE, SYNC_TAG_SIZE) &&
            syncConfirmTag(true, tag) && syncClient.write(tag, sizeof(tag)) == sizeof(tag);
  mbedtls_platform_zeroize(tag, sizeof(tag));
  syncFrameLen = 0;
  return ok;
}

bool syncAnswerServer() {
  size_t length = syncGet16(syncFrame + 8);
  size_t round1 = length >= 2 ? syncGet16(syncFrame + 10) : 0;
  if (!round1 || round1 + 2 >= length) return false;
  size_t round2 = 0;
  bool ok = mbedtls_ecjpake_read_round_one(&syncJpake, syncFrame + 12, round1) == 0 &&
            mbedtls_ecjpake_read_round_two(&syncJpake, syncFrame + 12 + round1, length - 2 - round1) == 0 &&
            mbedtls_ecjpake_write_round_two(&syncJpake, syncFrame + 2, SYNC_FRAME_MAX - 2 - SYNC_TAG_SIZE,
                                            &round2, syncRandom, nullptr) == 0 &&
            syncDeriveKeys() && syncConfirmTag(false, syncFrame + 2 + round2);
  size_t total = 2 + round2 + SYNC_TAG_SIZE;
  syncPut16(syncFrame, round2 + SYNC_TAG_SIZE);
  ok = ok && syncClient.write(syncFrame, total) == total;
  syncFrameLen = 0;
  return ok;
}

bool syncVerifyServer() {
  uint8_t tag[SYNC_TAG_SIZE];
  bool ok = syncConfirmTag(true, tag) && ctEqual(tag, syncFrame, SYNC_TAG_SIZE);
  mbedtls_platform_zeroize(tag, sizeof(tag));
  syncFrameLen = 0;
  return ok;
}

void syncSenderHandshake() {
  int frame = syncReadFrame(syncOffset == 0);
  if (frame == -1) { syncVersionMismatch(); return; }
  if (frame < 0) { syncFinish(false, tr(TXT_SYNC_AUTH_FAILED)); return; }
  if (frame == 1 && syncOffset == 0) {
    if (!syncAnswerHello()) { syncFinish(false, tr(TXT_SYNC_AUTH_FAILED)); return; }
    syncOffset = 1;
  } else if (frame == 1) {
    if (!syncVerifyClient()) { syncFinish(false, tr(TXT_SYNC_CHECK_CODE)); return; }
    syncProgress = millis();
    syncPhase = SYNC_WAIT_CONFIRM;
    return;
  }
  if (!syncClient.connected() || millis() - syncProgress >= SYNC_IO_MS)
    syncFinish(false, syncOffset ? tr(TXT_SYNC_CHECK_CODE) : tr(TXT_SYNC_DESTINATION_SILENT));
}

void syncReceiverHandshake() {
  if (syncOffset == 0) {
    int frame = syncReadFrame(true);
    if (frame == -1) { syncVersionMismatch(); return; }
    if (frame < 0 || (frame == 1 && !syncAnswerServer())) { syncFinish(false, tr(TXT_SYNC_AUTH_FAILED)); return; }
    if (frame == 1) syncOffset = 1;
  } else if (syncReadExact(SYNC_TAG_SIZE)) {
    if (!syncVerifyServer()) { syncFinish(false, tr(TXT_SYNC_AUTH_FAILED)); return; }
    syncOffset = 0;
    syncProgress = millis();
    syncPhase = SYNC_RECEIVING;
    return;
  }
  if ((!syncClient.connected() && !syncClient.available()) || millis() - syncProgress >= SYNC_WAIT_MS)
    syncFinish(false, syncOffset ? tr(TXT_SYNC_CHECK_CODE) : tr(TXT_SYNC_CONNECTION_FAILED));
}

void syncTick() {
  if (syncPhase == SYNC_OFF || syncPhase == SYNC_CHOOSE ||
       syncPhase == SYNC_FINISHED || syncPhase == SYNC_FAILED) return;
  if (millis() - syncStarted >= SYNC_SESSION_MS) {
    syncFinish(false, tr(TXT_SYNC_TIMEOUT)); return;
  }
  if (syncPhase == SYNC_SCANNING) {
    int count = WiFi.scanComplete();
    if (count == WIFI_SCAN_RUNNING) return;
    if (count < 0) { syncFinish(false, tr(TXT_SYNC_SCAN_FAILED)); return; }
    for (int i = 0; i < count && syncNetworkCount < 6; i++) {
      String ssid = WiFi.SSID(i);
      int security = WiFi.encryptionType(i);
      if (!ssid.startsWith("PassVault-Sync-") || ssid.length() != 21 ||
          (security != WIFI_AUTH_WPA2_PSK && security != WIFI_AUTH_WPA2_WPA3_PSK &&
           security != WIFI_AUTH_WPA3_PSK)) continue;
      bool duplicate = false;
      for (int j = 0; j < syncNetworkCount; j++) duplicate |= ssid == syncNetworks[j];
      if (!duplicate) strlcpy(syncNetworks[syncNetworkCount++], ssid.c_str(), 33);
    }
    WiFi.scanDelete();
    if (!syncNetworkCount) { syncFinish(false, tr(TXT_SYNC_NONE_FOUND)); return; }
    syncNetworkIndex = 0;
    strlcpy(syncSsid, syncNetworks[0], sizeof(syncSsid));
    syncPhase = SYNC_SELECT;
  } else if (syncPhase == SYNC_AP_WAIT) {
    syncClient = syncServer.accept();
    if (!syncClient) return;
    syncOffset = syncFrameLen = 0;
    syncProgress = millis();
    syncPhase = SYNC_HANDSHAKE;
  } else if (syncPhase == SYNC_HANDSHAKE) {
    if (syncSender) syncSenderHandshake();
    else syncReceiverHandshake();
  } else if (syncPhase == SYNC_WAIT_CONFIRM) {
    if (!syncClient.connected() || millis() - syncProgress >= SYNC_WAIT_MS)
      syncFinish(false, tr(TXT_SYNC_DESTINATION_SILENT));
  } else if (syncPhase == SYNC_CONNECTING) {
    if (millis() - syncProgress >= SYNC_IO_MS) { syncFinish(false, tr(TXT_SYNC_CHECK_CODE)); return; }
    if (WiFi.status() != WL_CONNECTED) return;
    if (!syncClient.connect(WiFi.gatewayIP(), SYNC_PORT, 1000) || !syncSendHello()) {
      syncFinish(false, tr(TXT_SYNC_CONNECTION_FAILED)); return;
    }
    syncOffset = 0;
    syncProgress = millis();
    syncPhase = SYNC_HANDSHAKE;
  } else if (syncPhase == SYNC_RECEIVING) {
    if (syncClient.available()) {
      size_t remaining = SYNC_PACKET_SIZE - syncOffset;
      int n = syncClient.read(syncPacket + syncOffset, min(remaining, size_t(256)));
      if (n > 0) { syncOffset += n; syncProgress = millis(); }
    }
    if (syncOffset == SYNC_PACKET_SIZE) {
      if (memcmp(syncPacket, SYNC_MAGIC, sizeof(SYNC_MAGIC)) || !syncCrypt(false)) {
        syncFinish(false, tr(TXT_SYNC_AUTH_FAILED)); return;
      }
      int r = syncMerge(syncPacket + SYNC_HEADER_SIZE, SYNC_DATA_SIZE, syncAdded, syncSkipped);
      syncAck[0] = r == 0 ? 0 : r == -2 ? 2 : r == -3 ? 3 : 1;
      syncAck[1] = syncAdded; syncAck[2] = syncSkipped;
      if (!syncReceipt(false) || syncClient.write(syncAck, sizeof(syncAck)) != sizeof(syncAck)) {
        syncFinish(false, r == 0 ? tr(TXT_SYNC_SAVED_REPLY_FAILED) : tr(TXT_SYNC_FAILED_REPLY_LOST)); return;
      }
      syncMessage = r == 0 ? tr(TXT_SYNC_RECEIVED) : r == -2 ? tr(TXT_SYNC_NO_SPACE) :
          r == -3 ? tr(TXT_SAVE_FAILED) : tr(TXT_SYNC_INVALID_DATA);
      syncWipePacket();
      syncProgress = millis();
      syncPhase = SYNC_REPLY_DRAIN;
    } else if ((!syncClient.connected() && !syncClient.available()) || millis() - syncProgress >= SYNC_WAIT_MS)
      syncFinish(false, tr(TXT_SYNC_INCOMPLETE));
  } else if (syncPhase == SYNC_REPLY_DRAIN) {
    if (millis() - syncProgress >= 500) syncFinish(syncAck[0] == 0, syncMessage);
  } else if (syncPhase == SYNC_SENDING) {
    size_t n = min(SYNC_PACKET_SIZE - syncOffset, size_t(256));
    if (!syncClient.connected() || syncClient.write(syncPacket + syncOffset, n) != n) {
      syncFinish(false, tr(TXT_SYNC_SEND_FAILED)); return;
    }
    syncOffset += n;
    syncProgress = millis();
    if (syncOffset == SYNC_PACKET_SIZE) {
      syncOffset = 0;
      syncPhase = SYNC_ACK;
    }
  } else if (syncPhase == SYNC_ACK) {
    if (syncClient.available()) {
      int n = syncClient.read(syncAck + syncOffset, sizeof(syncAck) - syncOffset);
      if (n > 0) { syncOffset += n; syncProgress = millis(); }
    }
    if (syncOffset == sizeof(syncAck)) {
      if (!syncReceipt(true) || syncAck[0] > 3 || syncAck[1] > MAX_CREDS || syncAck[2] > MAX_CREDS) {
        syncFinish(false, tr(TXT_SYNC_INVALID_REPLY)); return;
      }
      syncAdded = syncAck[1]; syncSkipped = syncAck[2];
      syncFinish(syncAck[0] == 0, syncAck[0] == 0 ? tr(TXT_SYNC_DESTINATION_CONFIRMED) :
          syncAck[0] == 2 ? tr(TXT_SYNC_DESTINATION_FULL) : tr(TXT_SYNC_DESTINATION_FAILED));
    } else if ((!syncClient.connected() && !syncClient.available()) || millis() - syncProgress >= SYNC_IO_MS) {
      syncFinish(false, tr(TXT_SYNC_UNCONFIRMED));
    }
  }
}

#endif
