from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
web = (root / 'include/vault_web.h').read_text()
guard = web[web.index('char      webToken'):web.index('void jsonEscAppend(')]
support = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <map>
#include <iostream>
struct String : std::string {
  using std::string::string;
  String(std::string s) : std::string(s) {}
};
bool ctEqual(const uint8_t* a, const uint8_t* b, size_t n) { return memcmp(a, b, n) == 0; }
unsigned long now = 1234, webLastRequest = 0;
unsigned long millis() { return now; }
struct IP { String toString() { return "192.168.4.1"; } };
struct { IP softAPIP() { return {}; } } WiFi;
struct Server {
  String host, token;
  int status = 0;
  std::map<std::string, std::string> headers;
  String hostHeader() { return host; }
  String header(const char*) { return token; }
  void sendHeader(const char* k, const char* v) { headers[k] = v; }
  void send(int code, const char*, const char*) { status = code; }
} server;
'''
checks = r'''
bool request(const char* host, const char* token, bool api = true) {
  server = Server{};server.host = host;server.token = token;
  return webAccept(api);
}
int main() {
  const char* valid = "0123456789abcdef0123456789abcdef";
  assert(!request("192.168.4.1", valid));
  strcpy(webToken, valid);
  assert(request("192.168.4.1", valid) && server.status == 0 && webLastRequest == now);
  assert(server.headers["X-Frame-Options"] == "DENY");
  assert(server.headers["Content-Security-Policy"].find("default-src 'self'") == 0);
  assert(server.headers["Cache-Control"] == "no-store");
  assert(request("192.168.4.1:80", valid));
  webLastRequest = 0;
  for (const char* host : {"", "evil.example", "192.168.4.1:8080", "192.168.4.10", "192.168.4.1.evil.example"}) {
    assert(!request(host, valid) && server.status == 403);
    assert(!request(host, "", false) && server.status == 403);
  }
  assert(webLastRequest == 0);
  for (const char* token : {"", "0123456789abcdef0123456789abcdee", "0123456789abcdef0123456789abcdef0"})
    assert(!request("192.168.4.1", token) && server.status == 403);
  assert(request("192.168.4.1", "", false));
  std::cout << "PASS: web Host allow-list, per-session token, page access and security headers\n";
}
'''
with tempfile.TemporaryDirectory(prefix='passvault-web-guard-') as temp:
    cpp = Path(temp) / 'test.cpp'
    binary = Path(temp) / 'test'
    cpp.write_text(support + guard + checks)
    compiler = shutil.which('clang++') or shutil.which('g++')
    subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', str(cpp), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
