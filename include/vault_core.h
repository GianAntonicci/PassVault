#ifndef VAULT_CORE_H
#define VAULT_CORE_H

#include <Preferences.h>
#include <nvs_flash.h>
#include <mbedtls/aes.h>
#include <mbedtls/sha256.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#include "config.h"
#include "localization.h"
#include "secure_random.h"

enum CredentialCategory : uint8_t {
  CATEGORY_NONE, CATEGORY_SOCIAL, CATEGORY_EMAIL, CATEGORY_BANK, CATEGORY_WORK, CATEGORY_COUNT
};
const char* const CATEGORY_LABELS[] = { "Sem tipo", "Redes Sociais", "Email", "Banco", "Trabalho" };

struct Credential {
  char name[33];
  char user[65];
  char pass[65];
  bool favorite;
  uint32_t useCount;
  uint8_t category;
};

Preferences prefs;
Credential  creds[MAX_CREDS];
int         credCount = 0;
uint8_t     aesKey[32];
uint8_t     salt[16];
unsigned long autoLockMs = AUTOLOCK_MS;
uint8_t displayBrightness = BRIGHTNESS_DEFAULT;
bool statusLedEnabled = true;
bool storageReady = false;

enum CredentialSort : uint8_t { SORT_ALPHA, SORT_RECENT, SORT_USED, SORT_CATEGORY, SORT_COUNT };
uint8_t credentialSort = SORT_ALPHA;
const char* const SORT_LABELS[] = { "Alfabetica", "Mais recente", "Mais usada", "Por tipo" };

bool setCredentialSort(uint8_t mode) {
  if (mode >= SORT_COUNT) return false;
  if (mode == credentialSort) return true;
  if (prefs.putUChar("sort", mode) != sizeof(uint8_t)) return false;
  credentialSort = mode;
  return true;
}

bool recordCredentialUse(int idx) {
  if (idx < 0 || idx >= credCount) return false;
  if (creds[idx].useCount == UINT32_MAX) return true;
  char key[4]; snprintf(key, sizeof(key), "u%d", idx);
  uint32_t count = creds[idx].useCount + 1;
  if (prefs.putUInt(key, count) != sizeof(uint32_t)) return false;
  creds[idx].useCount = count;
  return true;
}

bool validAutoLock(unsigned long ms) {
  for (size_t i = 0; i < AUTOLOCK_OPTION_COUNT; i++)
    if (ms == AUTOLOCK_OPTIONS_MS[i]) return true;
  return false;
}

bool setAutoLock(unsigned long ms) {
  if (!validAutoLock(ms) || prefs.putULong("autolock", ms) != sizeof(uint32_t)) return false;
  autoLockMs = ms;
  return true;
}

bool setTheme(uint8_t theme) {
  if (theme >= THEME_COUNT) return false;
  if (theme == activeTheme) return true;
  if (prefs.putUChar("theme", theme) != sizeof(uint8_t)) return false;
  activeTheme = theme;
  return true;
}

bool setBrightness(uint8_t percent) {
  if (percent < BRIGHTNESS_MIN || percent > BRIGHTNESS_MAX) return false;
  if (percent == displayBrightness) return true;
  if (prefs.putUChar("brightness", percent) != sizeof(uint8_t)) return false;
  displayBrightness = percent;
  return true;
}

bool setStatusLed(bool enabled) {
  if (enabled == statusLedEnabled) return true;
  if (prefs.putBool("led", enabled) != sizeof(bool)) return false;
  statusLedEnabled = enabled;
  return true;
}

bool setLanguage(uint8_t language) {
  if (language >= LANGUAGE_COUNT) return false;
  if (language == activeLanguage) return true;
  if (prefs.putUChar("language", language) != sizeof(uint8_t)) return false;
  activeLanguage = language;
  return true;
}

void deriveKeyV1(const char* pin) {
  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);
  mbedtls_sha256_starts(&ctx, 0);
  mbedtls_sha256_update(&ctx, salt, 16);
  mbedtls_sha256_update(&ctx, (const uint8_t*)pin, strlen(pin));
  mbedtls_sha256_finish(&ctx, aesKey);
  mbedtls_sha256_free(&ctx);
}

String hashPinV1(const char* pin) {
  uint8_t h1[32], h2[32];
  mbedtls_sha256_context ctx;

  mbedtls_sha256_init(&ctx);
  mbedtls_sha256_starts(&ctx, 0);
  mbedtls_sha256_update(&ctx, (const uint8_t*)pin, strlen(pin));
  mbedtls_sha256_finish(&ctx, h1);
  mbedtls_sha256_free(&ctx);

  mbedtls_sha256_init(&ctx);
  mbedtls_sha256_starts(&ctx, 0);
  mbedtls_sha256_update(&ctx, h1, 32);
  mbedtls_sha256_finish(&ctx, h2);
  mbedtls_sha256_free(&ctx);

  String hex = "";
  for (int i = 0; i < 32; i++) {
    char tmp[3];
    sprintf(tmp, "%02x", h2[i]);
    hex += tmp;
  }
  return hex;
}

constexpr size_t CIPHER_HEX_MAX = 512;

int storedCount(Preferences& store) {
  int count = store.getInt("cnt", 0);
  if (count >= 0 && count <= MAX_CREDS) return count;
  log_e("Corrupted credential count %d", count);
  return count < 0 ? 0 : MAX_CREDS;
}

constexpr size_t CRED_PLAIN_MAX = sizeof(Credential::name) + sizeof(Credential::user) + sizeof(Credential::pass);

void wipeString(String& value) {
  if (value.length()) mbedtls_platform_zeroize((void*)value.c_str(), value.length());
  value.clear();
}

bool splitCredential(const char* plain, Credential& out) {
  const char* p1 = strchr(plain, '|');
  const char* p2 = p1 ? strchr(p1 + 1, '|') : nullptr;
  if (!p1 || !p2) return false;
  size_t nameLen = min((size_t)(p1 - plain), sizeof(out.name) - 1);
  size_t userLen = min((size_t)(p2 - p1 - 1), sizeof(out.user) - 1);
  size_t passLen = min(strlen(p2 + 1), sizeof(out.pass) - 1);
  memcpy(out.name, plain, nameLen); out.name[nameLen] = 0;
  memcpy(out.user, p1 + 1, userLen); out.user[userLen] = 0;
  memcpy(out.pass, p2 + 1, passLen); out.pass[passLen] = 0;
  return true;
}

String encryptData(const char* plain, const uint8_t* key = aesKey) {
  size_t pLen = strlen(plain);
  uint8_t pad = 16 - (pLen % 16);
  size_t  bLen = pLen + pad;
  uint8_t* buf = (uint8_t*)malloc(bLen);
  memcpy(buf, plain, pLen);
  memset(buf + pLen, pad, pad);

  uint8_t iv[16];
  secureRandom(iv, 16);

  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  mbedtls_aes_setkey_enc(&aes, key, 256);
  uint8_t ivCopy[16];
  memcpy(ivCopy, iv, 16);
  mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_ENCRYPT, bLen, ivCopy, buf, buf);
  mbedtls_aes_free(&aes);

  String hex = "";
  for (int i = 0; i < 16; i++) {
    char tmp[3]; sprintf(tmp, "%02x", iv[i]); hex += tmp;
  }
  for (size_t i = 0; i < bLen; i++) {
    char tmp[3]; sprintf(tmp, "%02x", buf[i]); hex += tmp;
  }
  mbedtls_platform_zeroize(buf, bLen);
  free(buf);
  return hex;
}

String decryptData(const String& hexData, const uint8_t* key = aesKey) {
  if (hexData.length() < 64 || hexData.length() > CIPHER_HEX_MAX || hexData.length() % 32 != 0) return "";
  size_t totalBytes = hexData.length() / 2;
  uint8_t* raw = (uint8_t*)malloc(totalBytes);
  if (!raw) return "";
  for (size_t i = 0; i < totalBytes; i++) {
    char h[3] = { hexData[i*2], hexData[i*2+1], 0 };
    raw[i] = strtoul(h, NULL, 16);
  }
  uint8_t iv[16];
  memcpy(iv, raw, 16);
  size_t cLen = totalBytes - 16;
  uint8_t* cipher = raw + 16;

  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  mbedtls_aes_setkey_dec(&aes, key, 256);
  mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_DECRYPT, cLen, iv, cipher, cipher);
  mbedtls_aes_free(&aes);

  uint8_t pad = cLen ? cipher[cLen - 1] : 0;
  bool padOk = cLen > 0 && (cLen % 16) == 0 && pad >= 1 && pad <= 16;
  for (size_t i = 0; padOk && i < pad; i++) padOk = cipher[cLen - 1 - i] == pad;
  if (!padOk) {
    mbedtls_platform_zeroize(raw, totalBytes);
    free(raw);
    return "";
  }
  size_t plainLen = cLen - pad;
  char* plain = (char*)malloc(plainLen + 1);
  if (!plain) {
    mbedtls_platform_zeroize(raw, totalBytes);
    free(raw);
    return "";
  }
  memcpy(plain, cipher, plainLen);
  plain[plainLen] = 0;
  String result(plain);
  mbedtls_platform_zeroize(plain, plainLen);
  free(plain);
  mbedtls_platform_zeroize(raw, totalBytes);
  free(raw);
  return result;
}

void sha256Tagged(const uint8_t* in, size_t len, const char* tag, uint8_t* out) {
  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);
  mbedtls_sha256_starts(&ctx, 0);
  mbedtls_sha256_update(&ctx, in, len);
  mbedtls_sha256_update(&ctx, (const uint8_t*)tag, strlen(tag));
  mbedtls_sha256_finish(&ctx, out);
  mbedtls_sha256_free(&ctx);
}

bool derivePinKey(const char* pin, const uint8_t* pinSalt, uint8_t* key, uint8_t* verifier) {
  uint8_t master[32];
  int result = mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,
                                (const uint8_t*)pin, strlen(pin),
                                pinSalt, 16, KDF_ITERS,
                                sizeof(master), master);
  if (result == 0) {
    sha256Tagged(master, 32, "key", key);
    sha256Tagged(master, 32, "ver", verifier);
  }
  mbedtls_platform_zeroize(master, sizeof(master));
  return result == 0;
}

void deriveKeyV2(const char* pin, uint8_t* verifier) {
  derivePinKey(pin, salt, aesKey, verifier);
}

bool ctEqual(const uint8_t* a, const uint8_t* b, size_t n) {
  uint8_t d = 0;
  for (size_t i = 0; i < n; i++) d |= a[i] ^ b[i];
  return d == 0;
}

#define VAULT_FORMAT  2

void loadCredentials();
void saveSingleCred(int idx);

void finishMigration() {
  if (!prefs.isKey("pv2")) return;
  int n = storedCount(prefs);
  for (int i = 0; i < n; i++) {
    char mk[5], ck[5];
    sprintf(mk, "m%d", i);
    sprintf(ck, "c%d", i);
    if (!prefs.isKey(mk)) continue;
    prefs.putString(ck, prefs.getString(mk, ""));
    prefs.remove(mk);
  }
  prefs.remove("pin");
  prefs.remove("salt");
}

bool finishPinChange() {
  if (!prefs.getBool("pinchange", false)) return true;
  Preferences next;
  if (!next.begin("pvnext", true)) return false;
  uint8_t newSalt[16], verifier[32];
  int count = next.getInt("cnt", -1);
  uint8_t length = next.getUChar("plen", 0);
  bool ok = count >= 0 && count <= MAX_CREDS && length >= PIN_LEN_MIN && length <= PIN_LEN_MAX &&
            next.getBytes("salt2", newSalt, sizeof(newSalt)) == sizeof(newSalt) &&
            next.getBytes("pv2", verifier, sizeof(verifier)) == sizeof(verifier);
  for (int i = 0; ok && i < count; i++) {
    char key[5]; snprintf(key, sizeof(key), "c%d", i);
    String enc = next.getString(key, "");
    ok = enc.length() >= 64 && enc.length() % 32 == 0;
  }
  for (int i = 0; ok && i < count; i++) {
    char key[5]; snprintf(key, sizeof(key), "c%d", i);
    String enc = next.getString(key, "");
    ok = prefs.putString(key, enc) == enc.length();
  }
  if (ok) ok = prefs.putBytes("salt2", newSalt, sizeof(newSalt)) == sizeof(newSalt);
  if (ok) ok = prefs.putBytes("pv2", verifier, sizeof(verifier)) == sizeof(verifier);
  if (ok) ok = prefs.putUChar("plen", length) == sizeof(uint8_t);
  if (ok) ok = prefs.putUChar("ver", VAULT_FORMAT) == sizeof(uint8_t);
  if (ok) ok = prefs.remove("pinchange");
  next.end();
  mbedtls_platform_zeroize(newSalt, sizeof(newSalt));
  mbedtls_platform_zeroize(verifier, sizeof(verifier));
  if (ok && next.begin("pvnext", false)) { next.clear(); next.end(); }
  return ok;
}

enum PinChangeResult { PIN_CHANGE_FAILED, PIN_CHANGE_OK, PIN_CHANGE_PENDING };

PinChangeResult changePin(const char* pin) {
  size_t length = strlen(pin);
  if (length != PIN_LEN || prefs.getBool("pinchange", false)) return PIN_CHANGE_FAILED;
  for (size_t i = 0; i < length; i++)
    if (pin[i] < '0' || pin[i] > '9') return PIN_CHANGE_FAILED;
  if (credCount < 0 || credCount > MAX_CREDS || credCount != prefs.getInt("cnt", 0))
    return PIN_CHANGE_FAILED;

  Preferences next;
  if (!next.begin("pvnext", false)) return PIN_CHANGE_FAILED;
  uint8_t newSalt[16], key[32], verifier[32];
  secureRandom(newSalt, sizeof(newSalt));
  bool ok = next.clear() && derivePinKey(pin, newSalt, key, verifier);
  for (int i = 0; ok && i < credCount; i++) {
    char name[5]; snprintf(name, sizeof(name), "c%d", i);
    String enc = prefs.getString(name, "");
    if (enc.length() < 64 || enc.length() % 32 != 0) { ok = false; break; }
    String plain = decryptData(enc);
    int p1 = plain.indexOf('|'), p2 = plain.indexOf('|', p1 + 1);
    ok = p1 > 0 && p1 <= 32 && p2 > p1 && p2 - p1 - 1 <= 64 &&
         plain.length() - p2 - 1 <= 64;
    if (ok) {
      String encrypted = encryptData(plain.c_str(), key);
      ok = encrypted.length() >= 64 && encrypted.length() % 32 == 0 &&
           next.putString(name, encrypted) == encrypted.length();
    }
    wipeString(plain);
  }
  if (ok) ok = next.putInt("cnt", credCount) == sizeof(int32_t);
  if (ok) ok = next.putUChar("plen", length) == sizeof(uint8_t);
  if (ok) ok = next.putBytes("salt2", newSalt, sizeof(newSalt)) == sizeof(newSalt);
  if (ok) ok = next.putBytes("pv2", verifier, sizeof(verifier)) == sizeof(verifier);
  next.end();
  mbedtls_platform_zeroize(newSalt, sizeof(newSalt));
  mbedtls_platform_zeroize(key, sizeof(key));
  mbedtls_platform_zeroize(verifier, sizeof(verifier));
  if (!ok || prefs.putBool("pinchange", true) != sizeof(bool)) return PIN_CHANGE_FAILED;
  return finishPinChange() ? PIN_CHANGE_OK : PIN_CHANGE_PENDING;
}

void loadLanguagePreference() {
  uint8_t language = prefs.getUChar("language", 0);
  activeLanguage = language < LANGUAGE_COUNT ? language : 0;
}

bool storageBegin() {
  storageReady = false;
  if (!prefs.begin("pv", false) || !finishPinChange()) return false;
  finishMigration();
  unsigned long saved = prefs.getULong("autolock", AUTOLOCK_MS);
  autoLockMs = validAutoLock(saved) ? saved : AUTOLOCK_MS;
  uint8_t theme = prefs.getUChar("theme", 0);
  activeTheme = theme < THEME_COUNT ? theme : 0;
  uint8_t brightness = prefs.getUChar("brightness", BRIGHTNESS_DEFAULT);
  displayBrightness = brightness >= BRIGHTNESS_MIN && brightness <= BRIGHTNESS_MAX
                        ? brightness : BRIGHTNESS_DEFAULT;
  uint8_t mode = prefs.getUChar("sort", SORT_ALPHA);
  credentialSort = mode < SORT_COUNT ? mode : uint8_t(SORT_ALPHA);
  statusLedEnabled = prefs.getBool("led", true);
  loadLanguagePreference();
  storageReady = true;
  return true;
}

bool storageHasPin() {
  return prefs.isKey("pv2") || prefs.isKey("pin");
}

int storagePinLen() {
  int length = prefs.getUChar("plen", prefs.isKey("pin") ? PIN_LEN_MIN : PIN_LEN);
  if (length >= PIN_LEN_MIN && length <= PIN_LEN_MAX) return length;
  log_e("Corrupted PIN length %d", length);
  return PIN_LEN;
}

int storageFails() {
  return prefs.getUChar("fails", 0);
}

int storageAddFail() {
  int f = storageFails() + 1;
  prefs.putUChar("fails", f > 255 ? 255 : f);
  return f;
}

void storageResetFails() {
  if (storageFails()) prefs.putUChar("fails", 0);
}

bool storageWipe() {
  mbedtls_platform_zeroize(aesKey, sizeof(aesKey));
  mbedtls_platform_zeroize(creds, sizeof(creds));
  credCount = 0;
  storageReady = false;
  prefs.end();
  esp_err_t erased = nvs_flash_erase_partition(NVS_DEFAULT_PART_NAME);
  esp_err_t initialized = nvs_flash_init();
  if (erased == ESP_OK && initialized == ESP_OK) return true;
  log_e("NVS erase failed: %d/%d", erased, initialized);
  if (prefs.begin("pv", false)) prefs.clear();
  Preferences next;
  if (next.begin("pvnext", false)) { next.clear(); next.end(); }
  return false;
}

void setupPin(const char* pin) {
  uint8_t verifier[32];
  secureRandom(salt, 16);
  deriveKeyV2(pin, verifier);
  prefs.putUChar("plen", strlen(pin));
  prefs.putUChar("ver", VAULT_FORMAT);
  prefs.putBytes("salt2", salt, 16);
  prefs.putBytes("pv2", verifier, 32);
  mbedtls_platform_zeroize(verifier, sizeof(verifier));
}

void migrateV1(const char* pin) {
  loadCredentials();
  uint8_t verifier[32];
  secureRandom(salt, 16);
  deriveKeyV2(pin, verifier);
  for (int i = 0; i < credCount; i++) {
    char plain[CRED_PLAIN_MAX];
    snprintf(plain, sizeof(plain), "%s|%s|%s", creds[i].name, creds[i].user, creds[i].pass);
    char mk[5];
    sprintf(mk, "m%d", i);
    prefs.putString(mk, encryptData(plain));
    mbedtls_platform_zeroize(plain, sizeof(plain));
  }
  prefs.putUChar("plen", strlen(pin));
  prefs.putUChar("ver", VAULT_FORMAT);
  prefs.putBytes("salt2", salt, 16);
  prefs.putBytes("pv2", verifier, 32);
  mbedtls_platform_zeroize(verifier, sizeof(verifier));
  finishMigration();
}

bool verifyPin(const char* pin) {
  if (prefs.isKey("pv2")) {
    uint8_t stored[32], verifier[32];
    if (prefs.getBytes("salt2", salt, 16) != 16 || prefs.getBytes("pv2", stored, 32) != 32) {
      log_e("Corrupted PIN verifier");
      return false;
    }
    deriveKeyV2(pin, verifier);
    bool ok = ctEqual(stored, verifier, 32);
    mbedtls_platform_zeroize(verifier, sizeof(verifier));
    if (!ok) mbedtls_platform_zeroize(aesKey, sizeof(aesKey));
    return ok;
  }

  if (prefs.getBytes("salt", salt, 16) != 16) return false;
  String stored = prefs.getString("pin", "");
  if (stored.length() != 64) return false;
  String h = hashPinV1(pin);
  if (h.length() != stored.length() ||
      !ctEqual((const uint8_t*)h.c_str(), (const uint8_t*)stored.c_str(), h.length()))
    return false;
  deriveKeyV1(pin);
  migrateV1(pin);
  return true;
}

void saveSingleCred(int idx) {
  char plain[CRED_PLAIN_MAX];
  snprintf(plain, sizeof(plain), "%s|%s|%s", creds[idx].name, creds[idx].user, creds[idx].pass);
  String enc = encryptData(plain);
  mbedtls_platform_zeroize(plain, sizeof(plain));
  char key[4];
  sprintf(key, "c%d", idx);
  prefs.putString(key, enc);
  sprintf(key, "f%d", idx);
  prefs.putBool(key, creds[idx].favorite);
  sprintf(key, "u%d", idx);
  prefs.putUInt(key, creds[idx].useCount);
  sprintf(key, "t%d", idx);
  prefs.putUChar(key, creds[idx].category);
}

void loadCredentials() {
  credCount = storedCount(prefs);
  for (int i = 0; i < credCount; i++) {
    char key[4];
    sprintf(key, "f%d", i);
    creds[i].favorite = prefs.getBool(key, false);
    sprintf(key, "u%d", i);
    creds[i].useCount = prefs.getUInt(key, 0);
    sprintf(key, "t%d", i);
    uint8_t category = prefs.getUChar(key, CATEGORY_NONE);
    creds[i].category = category < CATEGORY_COUNT ? category : uint8_t(CATEGORY_NONE);
    sprintf(key, "c%d", i);
    String enc = prefs.getString(key, "");
    if (enc.length() == 0) continue;
    String plain = decryptData(enc);
    splitCredential(plain.c_str(), creds[i]);
    wipeString(plain);
  }
}

enum CredentialFieldError : uint8_t { FIELD_OK, FIELD_EMPTY, FIELD_LENGTH, FIELD_PIPE, FIELD_CONTROL };
const char* const FIELD_ERROR_CODES[] = { "", "empty", "length", "pipe", "control" };

uint8_t credentialFieldError(const char* value, size_t maxLength, bool allowPipe) {
  size_t length = strlen(value);
  if (!length) return FIELD_EMPTY;
  if (length > maxLength) return FIELD_LENGTH;
  for (const char* c = value; *c; c++) {
    if ((uint8_t)*c < 0x20 || *c == 0x7f) return FIELD_CONTROL;
    if (*c == '|' && !allowPipe) return FIELD_PIPE;
  }
  return FIELD_OK;
}

uint8_t credentialError(const char* name, const char* user, const char* pass) {
  uint8_t error = credentialFieldError(name, 32, false);
  if (!error) error = credentialFieldError(user, 64, false);
  if (!error) error = credentialFieldError(pass, 64, true);
  return error;
}

bool setCredentialCategory(int idx, uint8_t category) {
  if (idx < 0 || idx >= MAX_CREDS || category >= CATEGORY_COUNT) return false;
  char key[4]; snprintf(key, sizeof(key), "t%d", idx);
  if (prefs.putUChar(key, category) != sizeof(uint8_t)) return false;
  creds[idx].category = category;
  return true;
}

bool addCredential(const char* name, const char* user, const char* pass, bool favorite = false,
                   uint8_t category = CATEGORY_NONE) {
  if (credCount >= MAX_CREDS || credentialError(name, user, pass) ||
      !setCredentialCategory(credCount, category)) return false;
  strncpy(creds[credCount].name, name, 32); creds[credCount].name[32] = 0;
  strncpy(creds[credCount].user, user, 64); creds[credCount].user[64] = 0;
  strncpy(creds[credCount].pass, pass, 64); creds[credCount].pass[64] = 0;
  creds[credCount].favorite = favorite;
  creds[credCount].useCount = 0;
  saveSingleCred(credCount);
  credCount++;
  prefs.putInt("cnt", credCount);
  return true;
}

bool updateCredential(int idx, const char* name, const char* user, const char* pass,
                      uint8_t category = CATEGORY_COUNT) {
  if (idx < 0 || idx >= credCount || credentialError(name, user, pass)) return false;
  if (category != CATEGORY_COUNT && !setCredentialCategory(idx, category)) return false;
  strncpy(creds[idx].name, name, 32); creds[idx].name[32] = 0;
  strncpy(creds[idx].user, user, 64); creds[idx].user[64] = 0;
  strncpy(creds[idx].pass, pass, 64); creds[idx].pass[64] = 0;
  saveSingleCred(idx);
  return true;
}

bool setCredentialFavorite(int idx, bool favorite) {
  if (idx < 0 || idx >= credCount) return false;
  char key[4];
  sprintf(key, "f%d", idx);
  if (prefs.putBool(key, favorite) == 0) return false;
  creds[idx].favorite = favorite;
  return true;
}

bool credentialComesBefore(int a, int b) {
  if (credentialSort == SORT_CATEGORY && creds[a].category != creds[b].category) {
    int ca = creds[a].category ? creds[a].category : CATEGORY_COUNT;
    int cb = creds[b].category ? creds[b].category : CATEGORY_COUNT;
    return ca < cb;
  }
  if (creds[a].favorite != creds[b].favorite) return creds[a].favorite;
  if (credentialSort == SORT_RECENT) return a > b;
  if (credentialSort == SORT_USED && creds[a].useCount != creds[b].useCount)
    return creds[a].useCount > creds[b].useCount;
  int byName = strcasecmp(creds[a].name, creds[b].name);
  return byName != 0 ? byName < 0 : a < b;
}

int credentialDisplayIndex(int position) {
  if (position < 0 || position >= credCount) return -1;
  int order[MAX_CREDS];
  for (int i = 0; i < credCount; i++) {
    int j = i;
    while (j > 0 && credentialComesBefore(i, order[j - 1])) {
      order[j] = order[j - 1];
      j--;
    }
    order[j] = i;
  }
  return order[position];
}

bool deleteCredential(int idx) {
  if (idx < 0 || idx >= credCount) return false;
  for (int i = idx; i < credCount - 1; i++) {
    creds[i] = creds[i + 1];
    saveSingleCred(i);
  }
  credCount--;
  prefs.putInt("cnt", credCount);
  char key[4]; sprintf(key, "c%d", credCount);
  prefs.remove(key);
  sprintf(key, "f%d", credCount);
  prefs.remove(key);
  sprintf(key, "u%d", credCount);
  prefs.remove(key);
  sprintf(key, "t%d", credCount);
  prefs.remove(key);
  mbedtls_platform_zeroize(&creds[credCount], sizeof(Credential));
  return true;
}

#define BACKUP_ITERS_MIN  1000
#define BACKUP_ITERS_MAX  200000
#define BACKUP_TARGET_MS  4000
#define BACKUP_PROBE_ITERS 2000
#define BACKUP_PW_MIN     12
#define BACKUP_PW_LEGACY_MIN 8

String bytesToHex(const uint8_t* b, size_t n) {
  String hex = "";
  for (size_t i = 0; i < n; i++) { char t[3]; sprintf(t, "%02x", b[i]); hex += t; }
  return hex;
}

bool hexToBytes(const String& hex, uint8_t* out, size_t n) {
  if (hex.length() != n * 2) return false;
  for (size_t i = 0; i < n; i++) {
    char h[3] = { hex[i*2], hex[i*2+1], 0 };
    if (!isxdigit(h[0]) || !isxdigit(h[1])) return false;
    out[i] = strtoul(h, NULL, 16);
  }
  return true;
}

void deriveBackupKeys(const char* pw, const uint8_t* bsalt, int iters,
                      uint8_t* key, uint8_t* ver, uint8_t* macKey) {
  uint8_t master[32];
  mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,
                                (const uint8_t*)pw, strlen(pw),
                                bsalt, 16, iters, sizeof(master), master);
  sha256Tagged(master, 32, "bkey", key);
  sha256Tagged(master, 32, "bver", ver);
  sha256Tagged(master, 32, "bmac", macKey);
  mbedtls_platform_zeroize(master, sizeof(master));
}

int backupExportIterations() {
  uint8_t probeSalt[16] = {}, out[32];
  unsigned long started = micros();
  mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const uint8_t*)"PassVault", 9,
                                probeSalt, sizeof(probeSalt), BACKUP_PROBE_ITERS, sizeof(out), out);
  unsigned long elapsed = max(1UL, micros() - started);
  uint64_t scaled = (uint64_t)BACKUP_PROBE_ITERS * BACKUP_TARGET_MS * 1000ULL / elapsed;
  int iters = scaled >= BACKUP_ITERS_MAX ? BACKUP_ITERS_MAX : max((int)scaled / 1000 * 1000, KDF_ITERS);
  log_i("Backup KDF probe: %d iterations in %lu us, export uses %d", BACKUP_PROBE_ITERS, elapsed, iters);
  return iters;
}

void backupMac(const uint8_t* macKey, const String& saltHex,
               const String* entries, int n, uint8_t* out) {
  mbedtls_md_context_t ctx;
  mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
  mbedtls_md_hmac_starts(&ctx, macKey, 32);
  mbedtls_md_hmac_update(&ctx, (const uint8_t*)saltHex.c_str(), saltHex.length());
  for (int i = 0; i < n; i++) {
    mbedtls_md_hmac_update(&ctx, (const uint8_t*)",", 1);
    mbedtls_md_hmac_update(&ctx, (const uint8_t*)entries[i].c_str(), entries[i].length());
  }
  mbedtls_md_hmac_finish(&ctx, out);
  mbedtls_md_free(&ctx);
}

String exportBackup(const char* pw, int iters) {
  uint8_t bsalt[16], key[32], ver[32], macKey[32], mac[32];
  secureRandom(bsalt, 16);
  deriveBackupKeys(pw, bsalt, iters, key, ver, macKey);
  String saltHex = bytesToHex(bsalt, 16);

  static String entries[MAX_CREDS];
  for (int i = 0; i < credCount; i++) {
    char plain[CRED_PLAIN_MAX + 4];
    snprintf(plain, sizeof(plain), "%u|%c|%s|%s|%s", (unsigned)creds[i].category,
             creds[i].favorite ? '1' : '0', creds[i].name, creds[i].user, creds[i].pass);
    entries[i] = encryptData(plain, key);
    mbedtls_platform_zeroize(plain, sizeof(plain));
  }
  backupMac(macKey, String("3,") + saltHex, entries, credCount, mac);

  String json = "{\"app\":\"PassVault\",\"v\":3,\"iter\":" + String(iters) +
                ",\"salt\":\"" + saltHex + "\",\"ver\":\"" + bytesToHex(ver, 32) +
                "\",\"mac\":\"" + bytesToHex(mac, 32) + "\",\"creds\":[";
  for (int i = 0; i < credCount; i++) {
    if (i) json += ",";
    json += "\"" + entries[i] + "\"";
    entries[i] = "";
  }
  json += "]}";
  mbedtls_platform_zeroize(key, 32);
  mbedtls_platform_zeroize(macKey, 32);
  return json;
}

int importBackup(const char* pw, int iters, const String& saltHex, const String& verHex,
                 const String& macHex, const String* entries, int n, int* skipped, int version = 1) {
  uint8_t bsalt[16], fver[32], fmac[32], key[32], ver[32], macKey[32], mac[32];
  *skipped = 0;
  if ((version < 1 || version > 3) || iters < BACKUP_ITERS_MIN || iters > BACKUP_ITERS_MAX || n < 0 || n > MAX_CREDS ||
      !hexToBytes(saltHex, bsalt, 16) || !hexToBytes(verHex, fver, 32) ||
      !hexToBytes(macHex, fmac, 32)) return -2;

  deriveBackupKeys(pw, bsalt, iters, key, ver, macKey);
  int result = 0;
  if (!ctEqual(ver, fver, 32)) { result = -1; goto done; }
  backupMac(macKey, version >= 2 ? String(version) + "," + saltHex : saltHex, entries, n, mac);
  if (!ctEqual(mac, fmac, 32)) { result = -2; goto done; }

  for (int i = 0; i < n; i++) {
    String plain = decryptData(entries[i], key);
    const char* body = plain.c_str();
    bool favorite = false;
    uint8_t category = CATEGORY_NONE;
    bool valid = true;
    if (version == 3) {
      valid = body[0] >= '0' && body[0] < '0' + CATEGORY_COUNT && body[1] == '|';
      if (valid) { category = body[0] - '0'; body += 2; }
    }
    if (valid && version >= 2) {
      valid = (body[0] == '0' || body[0] == '1') && body[1] == '|';
      if (valid) { favorite = body[0] == '1'; body += 2; }
    }
    Credential parsed = {};
    if (valid && splitCredential(body, parsed) && parsed.name[0]) {
      bool dup = false;
      for (int j = 0; j < credCount && !dup; j++)
        dup = strcmp(parsed.name, creds[j].name) == 0 && strcmp(parsed.user, creds[j].user) == 0;
      if (dup || !addCredential(parsed.name, parsed.user, parsed.pass, favorite, category)) (*skipped)++;
      else result++;
    } else {
      (*skipped)++;
    }
    mbedtls_platform_zeroize(&parsed, sizeof(parsed));
    wipeString(plain);
  }
done:
  mbedtls_platform_zeroize(key, 32);
  mbedtls_platform_zeroize(macKey, 32);
  return result;
}

void clearMemory() {
  mbedtls_platform_zeroize(aesKey, sizeof(aesKey));
  mbedtls_platform_zeroize(creds, sizeof(creds));
  credCount = 0;
}

#endif
