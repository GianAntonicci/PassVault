from pathlib import Path
import ast
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
module = ast.parse((root / 'test/test_credential_sort.py').read_text())
support = next(ast.literal_eval(n.value) for n in module.body
               if isinstance(n, ast.Assign) and any(isinstance(t, ast.Name) and t.id == 'support' for t in n.targets))
core = (root / 'include/vault_core.h').read_text()
struct = core[core.index('enum CredentialCategory'):core.index('Preferences prefs;')]
fields = core[core.index('enum CredentialFieldError'):core.index('bool setCredentialCategory')]
fields += core[core.index('constexpr size_t CRED_PLAIN_MAX'):core.index('void wipeString(')]
data = (root / 'include/vault_sync_data.h').read_text().replace('#include "vault_core.h"', '')
transport = '\n'.join(line for line in (root / 'include/vault_sync.h').read_text().splitlines()
                      if not line.startswith('#include'))
fakes = r'''
#include <algorithm>
using std::min;
unsigned long now=100;
unsigned long millis() { return now; }
uint32_t fakeRandom() { static uint32_t x=1234; x=x*1664525+1013904223;return x; }
uint32_t secureRandomBelow(uint32_t b) { return fakeRandom()%b; }
constexpr int WIFI_OFF=0,WIFI_AP=1,WIFI_STA=2,WIFI_SCAN_FAILED=-2,WIFI_SCAN_RUNNING=-1;
constexpr int WIFI_AUTH_OPEN=0,WIFI_AUTH_WPA2_PSK=3,WIFI_AUTH_WPA3_PSK=6,WIFI_AUTH_WPA2_WPA3_PSK=7,WL_CONNECTED=3;
struct FakeWifi {
  int modeValue=0,statusValue=0,scanResult=0,auth=-1;
  bool apOk=true,wpa3Ok=true,reconnect=true,persist=true;
  std::vector<String> networks;
  std::vector<int> security;
  void mode(int v) { modeValue=v; }
  void persistent(bool b) { persist=b; }
  void setAutoReconnect(bool b) { reconnect=b; }
  void scanDelete() {}
  void disconnect(bool,bool) { statusValue=0; }
  void softAPdisconnect(bool) {}
  bool softAP(const char*,const char*,int,int,int,bool=false,int mode=WIFI_AUTH_WPA2_PSK) {
    if(mode==WIFI_AUTH_WPA2_WPA3_PSK && !wpa3Ok) return false;
    auth=mode;return apOk;
  }
  int scanNetworks(bool) { return WIFI_SCAN_RUNNING; }
  int scanComplete() { return scanResult; }
  String SSID(int i) { return networks[i]; }
  int encryptionType(int i) { return security[i]; }
  void begin(const char*,const char*) {}
  int status() { return statusValue; }
  int gatewayIP() { return 1; }
} WiFi;
std::vector<uint8_t> incoming,outgoing;
size_t inputOffset=0, readLimit=256;
bool link=false,offered=false,connectOk=true,writeOk=true;
struct WiFiClient {
  bool active=false;
  void stop() { active=false;link=false; }
  bool connected() { return active && link; }
  explicit operator bool() { return active; }
  int available() { return incoming.size()-inputOffset; }
  int read(uint8_t* p,size_t n) {
    n=min(n,min(readLimit,incoming.size()-inputOffset));
    memcpy(p,incoming.data()+inputOffset,n);inputOffset+=n;return n;
  }
  size_t write(const uint8_t* p,size_t n) {
    if (!writeOk) return 0;
    outgoing.insert(outgoing.end(),p,p+n);return n;
  }
  bool connect(int,int,int) { active=link=connectOk;return active; }
};
struct WiFiServer {
  WiFiServer(int) {}
  void end() {}
  void begin() {}
  WiFiClient accept() { WiFiClient c;c.active=offered;offered=false;return c; }
};
constexpr int MBEDTLS_MD_SHA256=0,MBEDTLS_CIPHER_ID_AES=0,MBEDTLS_GCM_ENCRYPT=1;
constexpr int MBEDTLS_ECJPAKE_CLIENT=0,MBEDTLS_ECJPAKE_SERVER=1,MBEDTLS_ECP_DP_SECP256R1=0;
const void* mbedtls_md_info_from_type(int) { return nullptr; }
int mbedtls_md_hmac(const void*, const uint8_t* key,size_t k,const uint8_t* p,size_t n,uint8_t* out) {
  uint8_t tmp[32]={};
  for(size_t i=0;i<k;i++)tmp[i%32]^=key[i];
  for(size_t i=0;i<n;i++)tmp[i%32]^=p[i]+i;
  memcpy(out,tmp,32);return 0;
}
int mbedtls_hkdf(const void*,const uint8_t* salt,size_t sl,const uint8_t* ikm,size_t il,const uint8_t* info,size_t nl,uint8_t* out,size_t ol) {
  for(size_t i=0;i<ol;i++)out[i]=ikm[i%il]^salt[i%sl]^info[i%nl]^uint8_t(i);return 0;
}
int jpakeLive=0;
struct mbedtls_ecjpake_context { int role; uint8_t secret[12]; };
void mbedtls_ecjpake_init(mbedtls_ecjpake_context* c) { memset(c,0,sizeof(*c));jpakeLive++; }
void mbedtls_ecjpake_free(mbedtls_ecjpake_context* c) { memset(c,0,sizeof(*c));jpakeLive--; }
int mbedtls_ecjpake_setup(mbedtls_ecjpake_context* c,int role,int,int,const unsigned char* s,size_t n) {
  if(n!=12)return -1;c->role=role;memcpy(c->secret,s,12);return 0;
}
int jpakeWrite(mbedtls_ecjpake_context* c,char round,unsigned char* b,size_t len,size_t* olen) {
  if(len<6)return -1;b[0]='R';b[1]=round;b[2]=c->role;memset(b+3,'z',3);*olen=6;return 0;
}
int jpakeRead(mbedtls_ecjpake_context* c,char round,const unsigned char* b,size_t len) {
  return len==6 && b[0]=='R' && b[1]==round && b[2]==!c->role && b[3]=='z' && b[4]=='z' && b[5]=='z' ? 0 : -1;
}
using Rng=int(*)(void*,unsigned char*,size_t);
int mbedtls_ecjpake_write_round_one(mbedtls_ecjpake_context* c,unsigned char* b,size_t l,size_t* o,Rng,void*) { return jpakeWrite(c,'1',b,l,o); }
int mbedtls_ecjpake_write_round_two(mbedtls_ecjpake_context* c,unsigned char* b,size_t l,size_t* o,Rng,void*) { return jpakeWrite(c,'2',b,l,o); }
int mbedtls_ecjpake_read_round_one(mbedtls_ecjpake_context* c,const unsigned char* b,size_t l) { return jpakeRead(c,'1',b,l); }
int mbedtls_ecjpake_read_round_two(mbedtls_ecjpake_context* c,const unsigned char* b,size_t l) { return jpakeRead(c,'2',b,l); }
int mbedtls_ecjpake_derive_secret(mbedtls_ecjpake_context* c,unsigned char* b,size_t l,size_t* o,Rng,void*) {
  for(size_t i=0;i<l;i++)b[i]=c->secret[i%12]^0x5a;*o=l;return 0;
}
struct mbedtls_gcm_context { uint8_t key[32]; };
void mbedtls_gcm_init(mbedtls_gcm_context*) {}
void mbedtls_gcm_free(mbedtls_gcm_context*) {}
int mbedtls_gcm_setkey(mbedtls_gcm_context* c,int,const uint8_t* key,int) { memcpy(c->key,key,32);return 0; }
void fakeTag(mbedtls_gcm_context* c,const uint8_t* iv,const uint8_t* aad,size_t a,const uint8_t* body,size_t n,uint8_t* tag) {
  memset(tag,0,16);
  for(size_t i=0;i<32;i++)tag[i%16]^=c->key[i];
  for(size_t i=0;i<12;i++)tag[i%16]^=iv[i];
  for(size_t i=0;i<a;i++)tag[i%16]^=aad[i];
  for(size_t i=0;i<n;i++)tag[i%16]^=body[i];
}
int mbedtls_gcm_crypt_and_tag(mbedtls_gcm_context* c,int,size_t n,const uint8_t* iv,size_t,const uint8_t* aad,size_t a,const uint8_t* in,uint8_t* out,size_t,uint8_t* tag) {
  for(size_t i=0;i<n;i++)out[i]=in[i]^c->key[i%32];fakeTag(c,iv,aad,a,out,n,tag);return 0;
}
int mbedtls_gcm_auth_decrypt(mbedtls_gcm_context* c,size_t n,const uint8_t* iv,size_t,const uint8_t* aad,size_t a,const uint8_t* tag,size_t,const uint8_t* in,uint8_t* out) {
  uint8_t actual[16];fakeTag(c,iv,aad,a,in,n,actual);
  if(memcmp(actual,tag,16))return -1;
  for(size_t i=0;i<n;i++)out[i]=in[i]^c->key[i%32];return 0;
}
'''
checks = r'''
using Bytes=std::vector<uint8_t>;
uint8_t challenge[16];
void clearIo() { incoming.clear();outgoing.clear();inputOffset=0;readLimit=256;writeOk=true;connectOk=true; }
void feed(const Bytes& b) { incoming.insert(incoming.end(),b.begin(),b.end()); }
void assertOff() {
  assert(WiFi.modeValue==WIFI_OFF && !syncPacket && !link && jpakeLive==0 && !syncJpakeReady);
  for(char c:syncCode)assert(c==0);
  for(uint8_t c:syncChallenge)assert(c==0);
  for(uint8_t c:syncKeys)assert(c==0);
}
Bytes keysFor(const std::string& code) {
  uint8_t secret[32];Bytes keys(96);
  for(int i=0;i<32;i++)secret[i]=code[i%12]^0x5a;
  mbedtls_hkdf(nullptr,challenge,16,secret,32,(const uint8_t*)SYNC_KEY_INFO,sizeof(SYNC_KEY_INFO)-1,keys.data(),96);
  return keys;
}
Bytes tagFor(const std::string& code,const char* label) {
  Bytes keys=keysFor(code),tag(32);
  mbedtls_md_hmac(nullptr,keys.data()+64,32,(const uint8_t*)label,strlen(label),tag.data());
  return tag;
}
Bytes round(char n,uint8_t role) { return {'R',uint8_t(n),role,'z','z','z'}; }
Bytes hello(const uint8_t* magic=SYNC_MAGIC) {
  Bytes b(magic,magic+8);b.push_back(0);b.push_back(22);
  b.insert(b.end(),challenge,challenge+16);Bytes r=round('1',0);b.insert(b.end(),r.begin(),r.end());
  return b;
}
Bytes serverHello() {
  Bytes b(SYNC_MAGIC,SYNC_MAGIC+8);b.push_back(0);b.push_back(14);b.push_back(0);b.push_back(6);
  Bytes r1=round('1',1),r2=round('2',1);
  b.insert(b.end(),r1.begin(),r1.end());b.insert(b.end(),r2.begin(),r2.end());return b;
}
Bytes clientFinish(const std::string& code,Bytes r=round('2',0)) {
  Bytes b={0,38};b.insert(b.end(),r.begin(),r.end());
  Bytes t=tagFor(code,SYNC_CLIENT_LABEL);b.insert(b.end(),t.begin(),t.end());return b;
}
void tickWhile(SyncPhase phase,int limit=2000) { for(int i=0;syncPhase==phase && i<limit;i++){now++;syncTick();} }
std::string startSender() {
  syncStop();clearIo();syncStartSender();assert(syncPhase==SYNC_AP_WAIT);
  offered=link=true;syncTick();assert(syncPhase==SYNC_HANDSHAKE && outgoing.empty());
  return syncCode;
}
void senderHandshake(const std::string& code) {
  feed(hello());readLimit=3;
  for(int i=0;i<100 && outgoing.empty();i++)syncTick();
  assert(syncPhase==SYNC_HANDSHAKE && outgoing==serverHello());
  outgoing.clear();feed(clientFinish(code));tickWhile(SYNC_HANDSHAKE);
}
void loadOne() {
  credCount=1;memset(creds,0,sizeof(creds));
  strcpy(creds[0].name,"mail");strcpy(creds[0].user,"me");strcpy(creds[0].pass,"p|secret");
}
void receiverReady(const std::string& code) {
  syncStop();clearIo();prefs=Preferences();credCount=0;
  strcpy(syncSsid,"PassVault-Sync-ABC123");strcpy(syncCode,code.c_str());
  syncStarted=syncProgress=now;syncConnect();assert(syncPhase==SYNC_CONNECTING && !syncSender);
  WiFi.statusValue=WL_CONNECTED;syncTick();
  assert(syncPhase==SYNC_HANDSHAKE && outgoing==hello());
  outgoing.clear();feed(serverHello());readLimit=5;
  for(int i=0;i<100 && outgoing.empty();i++)syncTick();
  assert(syncPhase==SYNC_HANDSHAKE && outgoing==clientFinish(code));
  outgoing.clear();
}
int main() {
  memset(challenge,42,16);
  std::string code=startSender();
  assert(code.size()==12 && strlen(syncSsid)==21 && !WiFi.persist && WiFi.auth==WIFI_AUTH_WPA2_WPA3_PSK);
  senderHandshake(code);
  assert(syncPhase==SYNC_WAIT_CONFIRM && outgoing==tagFor(code,SYNC_SERVER_LABEL));
  assert(jpakeLive==0 && !syncJpakeReady);
  outgoing.clear();loadOne();
  syncConfirmSend();assert(syncPhase==SYNC_SENDING);
  tickWhile(SYNC_SENDING);
  assert(syncPhase==SYNC_ACK && outgoing.size()==SYNC_PACKET_SIZE && syncPacket);
  Bytes packet=outgoing;
  memset(syncAck,0,sizeof(syncAck));syncAck[1]=1;assert(syncReceipt(false));
  incoming.assign(syncAck,syncAck+sizeof(syncAck));inputOffset=0;
  tickWhile(SYNC_ACK);
  assert(syncPhase==SYNC_FINISHED && syncAdded==1);assertOff();

  startSender();WiFi.wpa3Ok=false;startSender();assert(WiFi.auth==WIFI_AUTH_WPA2_PSK);WiFi.wpa3Ok=true;
  for(int variant=0;variant<3;variant++) {
    std::string current=startSender();senderHandshake(current);
    assert(syncPhase==SYNC_WAIT_CONFIRM);
    outgoing.clear();loadOne();syncConfirmSend();tickWhile(SYNC_SENDING);
    memset(syncAck,0,sizeof(syncAck));syncAck[1]=1;syncReceipt(false);
    incoming.assign(syncAck,syncAck+sizeof(syncAck));inputOffset=0;
    if(variant==0)incoming[3]^=1;
    if(variant==1)incoming[1]^=1;
    if(variant==2) { incoming.clear();now+=SYNC_IO_MS; }
    tickWhile(SYNC_ACK);
    assert(syncPhase==SYNC_FAILED);assertOff();
  }
  for(int variant=0;variant<3;variant++) {
    std::string current=startSender();
    feed(hello());for(int i=0;i<10 && outgoing.empty();i++)syncTick();
    assert(outgoing==serverHello());outgoing.clear();
    if(variant==0) feed(clientFinish("000000000000"));
    if(variant==1) feed(clientFinish(current,round('2',1)));
    if(variant==2) link=false;
    tickWhile(SYNC_HANDSHAKE);
    assert(syncPhase==SYNC_FAILED && strcmp(syncMessage,tr(TXT_SYNC_CHECK_CODE))==0 && outgoing.empty());
    assertOff();
    offered=true;syncTick();assert(syncPhase==SYNC_FAILED);
  }
  const uint8_t oldMagic[8]={'P','V','S','Y','N','C',0,1};
  for(int variant=0;variant<2;variant++) {
    startSender();
    if(variant==0) feed(hello(oldMagic));
    else feed(Bytes(16,42));
    tickWhile(SYNC_HANDSHAKE);
    assert(syncPhase==SYNC_FAILED && strcmp(syncMessage,tr(TXT_SYNC_VERSION))==0);
    assert(strcmp(syncDetail,tr(TXT_SYNC_UPDATE_BOTH))==0 && outgoing.empty());assertOff();
  }
  startSender();now+=SYNC_IO_MS;syncTick();
  assert(syncPhase==SYNC_FAILED && strcmp(syncMessage,tr(TXT_SYNC_DESTINATION_SILENT))==0);assertOff();
  startSender();Bytes huge=hello();huge[8]=0xff;feed(huge);tickWhile(SYNC_HANDSHAKE);
  assert(syncPhase==SYNC_FAILED && strcmp(syncMessage,tr(TXT_SYNC_AUTH_FAILED))==0);assertOff();

  for(int variant=0;variant<5;variant++) {
    receiverReady(code);
    feed(tagFor(code,SYNC_SERVER_LABEL));tickWhile(SYNC_HANDSHAKE);
    assert(syncPhase==SYNC_RECEIVING);
    Bytes data=packet;readLimit=37;
    if(variant==1) data[SYNC_HEADER_SIZE+5]^=1;
    if(variant==2) data[25]^=1;
    if(variant==3) data[7]++;
    if(variant==4) data.resize(120);
    feed(data);
    for(int ticks=0;(syncPhase==SYNC_RECEIVING || syncPhase==SYNC_REPLY_DRAIN) && ticks<1000;ticks++) {
      now++;syncTick();if(inputOffset<incoming.size())assert(credCount==0);
      if(variant==4 && inputOffset==incoming.size()) link=false;
    }
    assert(syncPhase==(variant==0?SYNC_FINISHED:SYNC_FAILED));assertOff();
    assert(credCount==(variant==0?1:0));
    if(!variant)assert(strcmp(creds[0].pass,"p|secret")==0 && outgoing.size()==sizeof(syncAck));
  }
  for(int variant=0;variant<3;variant++) {
    receiverReady(code);
    if(variant==0) { Bytes t=tagFor(code,SYNC_SERVER_LABEL);t[0]^=1;feed(t); }
    if(variant==1) feed(tagFor(code,SYNC_CLIENT_LABEL));
    if(variant==2) link=false;
    tickWhile(SYNC_HANDSHAKE);
    assert(syncPhase==SYNC_FAILED);assertOff();
    assert(strcmp(syncMessage,tr(variant==2?TXT_SYNC_CHECK_CODE:TXT_SYNC_AUTH_FAILED))==0);
  }
  for(int variant=0;variant<3;variant++) {
    syncStop();clearIo();strcpy(syncCode,code.c_str());syncStarted=now;syncConnect();
    WiFi.statusValue=WL_CONNECTED;syncTick();assert(syncPhase==SYNC_HANDSHAKE);
    if(variant==0) { Bytes old(oldMagic,oldMagic+8);old.resize(SYNC_PACKET_SIZE);feed(old); }
    if(variant==1) { Bytes bad=serverHello();bad[14]=0;feed(bad); }
    if(variant==2) now+=SYNC_WAIT_MS;
    tickWhile(SYNC_HANDSHAKE);
    assert(syncPhase==SYNC_FAILED);assertOff();
    assert(strcmp(syncMessage,tr(variant==0?TXT_SYNC_VERSION:variant==1?TXT_SYNC_AUTH_FAILED:TXT_SYNC_CONNECTION_FAILED))==0);
  }
  syncStop();clearIo();strcpy(syncCode,code.c_str());syncConnect();connectOk=false;
  WiFi.statusValue=WL_CONNECTED;syncTick();assert(syncPhase==SYNC_FAILED);assertOff();
  startSender();now+=SYNC_SESSION_MS;syncTick();assert(syncPhase==SYNC_FAILED);assertOff();
  syncStartScan();
  WiFi.networks={"home","PassVault-Sync-ABC123","PassVault-Sync-ABC123","PassVault-Sync-123ABC","PassVault-Sync-WPA3XX","PassVault-Sync-SAE123"};
  WiFi.security={3,3,3,0,7,6};WiFi.scanResult=6;syncTick();
  assert(syncPhase==SYNC_SELECT && syncNetworkCount==3 && !WiFi.reconnect);
  strcpy(syncCode,"123456789012");syncConnect();assert(syncPhase==SYNC_CONNECTING);
  now+=SYNC_IO_MS;syncTick();assert(syncPhase==SYNC_FAILED);assertOff();
  syncStartSender();syncStop();assert(syncPhase==SYNC_OFF);assertOff();
  WiFi.apOk=false;
  for(int language=0;language<LANGUAGE_COUNT;language++) {
    activeLanguage=language;
    syncStartSender();assert(syncPhase==SYNC_FAILED);assertOff();
    assert(strcmp(syncMessage,tr(TXT_SYNC_AP_FAILED))==0);
    WiFi.apOk=true;syncStartSender();now+=SYNC_SESSION_MS;syncTick();
    assert(syncPhase==SYNC_FAILED && strcmp(syncMessage,tr(TXT_SYNC_TIMEOUT))==0);
    WiFi.apOk=false;
  }
  std::cout << "Sync J-PAKE handshake, key confirmation, single attempt, version mismatch, framing, tampering, receipts, timeouts and cleanup passed\n";
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'transport.cpp'
    src.write_text(support + '\n#include "localization.h"\n' + struct + '\nCredential creds[MAX_CREDS]; int credCount=0;\n' + fields + data + fakes + transport + checks)
    exe = Path(tmp) / 'transport'
    subprocess.run(['c++', '-std=c++17', '-I', str(root / 'include'), str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
