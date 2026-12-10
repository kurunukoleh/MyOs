#include "MyOS.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_wifi.h>
#include <freertos/queue.h>
#include <ctime>

namespace {
constexpr char CHECK_URL[] = "https://connectivitycheck.gstatic.com/generate_204";
constexpr uint32_t CONNECT_TIMEOUT = 15000;
constexpr uint32_t RETRY_DELAY = 15000;
constexpr uint32_t SCAN_TIMEOUT = 18000;
constexpr size_t MAX_NETWORKS = 16;

struct Credentials {
  char ssid[33] = {};
  char pass[65] = {};
};

struct AccessPoint {
  String ssid;
  bool secured;
};

enum class NetworkView { Menu, Scan, Password, Forget };
NetworkView view = NetworkView::Menu;
Preferences wifiStore;
Credentials saved, candidate;
bool storeReady = false, wifiStarted = false, connecting = false, testingCredentials = false;
bool wasOnline = false, scanning = false;
uint32_t attemptStarted = 0, lastDisconnect = 0, scanStarted = 0;
AccessPoint accessPoints[MAX_NETWORKS];
size_t networkCount = 0;
int menuRow = 0, scanRow = 0;
Keyboard passwordKeys;
String password, selectedSsid, wifiMessage, scanMessage, requestMessage;

struct Request {
  char url[193];
};
struct Response {
  int code;
  esp_err_t error;
  char preview[97];
};
QueueHandle_t requests = nullptr, responses = nullptr;
bool requestPending = false;
String lastRequest = "HTTPS not tested";

bool connected() {
  return wifiStarted && WiFi.status() == WL_CONNECTED;
}

void connect(const Credentials& credentials) {
  connecting = true;
  wifiMessage = "";
  attemptStarted = millis();
  WiFi.begin(credentials.ssid, credentials.pass);
}

void tryNetwork(const String& ssid, const String& pass) {
  ssid.toCharArray(candidate.ssid, sizeof(candidate.ssid));
  pass.toCharArray(candidate.pass, sizeof(candidate.pass));
  WiFi.disconnect(false, false);
  testingCredentials = true;
  connect(candidate);
  password = "";
  view = NetworkView::Menu;
}

void forgetNetwork() {
  if (storeReady && wifiStore.isKey("network") && !wifiStore.remove("network")) {
    wifiMessage = "Could not erase WiFi";
    return;
  }
  saved = {};
  candidate = {};
  password = "";
  testingCredentials = false;
  connecting = false;
  WiFi.disconnect(false, false);
  wifiMessage = "Network forgotten";
}

void startScan() {
  if (scanning) {
    view = NetworkView::Scan;
    return;
  }
  if (!wifiStarted || connecting) {
    wifiMessage = "Wait before scanning";
    return;
  }
  view = NetworkView::Scan;
  scanRow = 0;
  networkCount = 0;
  scanMessage = "";
  scanStarted = millis();
  WiFi.scanDelete();
  scanning = WiFi.scanNetworks(true) != WIFI_SCAN_FAILED;
  if (!scanning) scanMessage = "Scan failed";
}

void pollScan(uint32_t now) {
  const int count = WiFi.scanComplete();
  if (count == WIFI_SCAN_RUNNING && now - scanStarted < SCAN_TIMEOUT) return;
  scanning = false;
  if (count >= 0) {
    for (int i = 0; i < count && networkCount < MAX_NETWORKS; ++i) {
      const String ssid = WiFi.SSID(i);
      if (ssid.isEmpty()) continue;
      const bool secured = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
      bool duplicate = false;
      for (size_t j = 0; j < networkCount; ++j) {
        if (accessPoints[j].ssid == ssid && accessPoints[j].secured == secured) duplicate = true;
      }
      if (!duplicate) accessPoints[networkCount++] = {ssid, secured};
    }
    if (!networkCount) scanMessage = "No networks found";
  } else {
    if (count == WIFI_SCAN_RUNNING) esp_wifi_scan_stop();
    scanMessage = "Scan failed";
  }
  WiFi.scanDelete();
}

void httpsWorker(void*) {
  Request request{};
  while (xQueueReceive(requests, &request, portMAX_DELAY) == pdTRUE) {
    Response response{};
    esp_http_client_config_t config{};
    config.url = request.url;
    config.timeout_ms = 5000;
    config.disable_auto_redirect = true;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    esp_http_client_handle_t client = esp_http_client_init(&config);
    response.error = client ? esp_http_client_open(client, 0) : ESP_ERR_NO_MEM;
    if (response.error == ESP_OK) {
      const int64_t length = esp_http_client_fetch_headers(client);
      if (length < 0 && !esp_http_client_is_chunked_response(client)) {
        response.error = ESP_FAIL;
      } else {
        response.code = esp_http_client_get_status_code(client);
        if (length > 0 || esp_http_client_is_chunked_response(client)) {
          const int limit = sizeof(response.preview) - 1;
          const int read = esp_http_client_read(client, response.preview,
                                               length > 0 && length < limit ? length : limit);
          for (int i = 0; i < read; ++i) {
            const auto c = static_cast<unsigned char>(response.preview[i]);
            if (c < 32 || c > 126) response.preview[i] = ' ';
          }
          response.preview[read > 0 ? read : 0] = '\0';
        }
      }
    }
    if (client) esp_http_client_cleanup(client);
    xQueueOverwrite(responses, &response);
  }
  vTaskDelete(nullptr);
}

bool startHttpsWorker() {
  requests = xQueueCreate(1, sizeof(Request));
  responses = xQueueCreate(1, sizeof(Response));
  if (requests && responses &&
      xTaskCreate(httpsWorker, "myos-https", 8192, nullptr, 1, nullptr) == pdPASS) return true;
  if (requests) vQueueDelete(requests);
  if (responses) vQueueDelete(responses);
  requests = nullptr;
  responses = nullptr;
  return false;
}

String displayName(const String& name) {
  String clean = name;
  for (size_t i = 0; i < clean.length(); ++i) {
    if (static_cast<unsigned char>(clean[i]) < 32) clean.setCharAt(i, '?');
  }
  return clean;
}

void drawScan() {
  beginPage("WI-FI NETWORKS");
  if (scanning) printLine(20, "Scanning...");
  if (!scanMessage.isEmpty()) printLine(20, scanMessage);
  const int first = max(0, scanRow - 3);
  for (int i = first; i < static_cast<int>(networkCount) && i < first + 4; ++i) {
    printLine(12 + (i - first) * 9, String(i == scanRow ? ">" : " ") +
              (accessPoints[i].secured ? "* " : "  ") + displayName(accessPoints[i].ssid));
  }
  printLine(55, "Push pick  Hold back");
}
}  // namespace

String networkStatus() {
  if (connected()) return "IP " + WiFi.localIP().toString();
  return connecting ? "Connecting..." : "WiFi offline";
}

String httpsStatus() {
  return requestPending ? "HTTPS running..." : lastRequest;
}

String requestHttps(const String& url) {
  String target = url;
  target.trim();
  if (!target.startsWith("https://") || target.length() <= 8 || target.length() > 192) {
    return "Use https://URL";
  }
  for (size_t i = 8; i < target.length(); ++i) {
    const auto c = static_cast<unsigned char>(target[i]);
    if (c <= 32 || c >= 127) return "Invalid URL";
  }
  if (!connected()) return "Connect WiFi first";
  if (time(nullptr) <= 1700000000) return "Waiting for NTP";
  if (requestPending) return httpsStatus();
  if (!requests && !startHttpsWorker()) return "HTTPS task failed";
  Request request{};
  target.toCharArray(request.url, sizeof(request.url));
  if (xQueueSend(requests, &request, 0) != pdTRUE) return "HTTPS queue busy";
  requestPending = true;
  return httpsStatus();
}

void startNetwork() {
  storeReady = wifiStore.begin("myos-wifi", false);
  if (storeReady && wifiStore.getBytesLength("network") == sizeof(saved)) {
    wifiStore.getBytes("network", &saved, sizeof(saved));
    saved.ssid[sizeof(saved.ssid) - 1] = '\0';
    saved.pass[sizeof(saved.pass) - 1] = '\0';
  }
}

void tickNetwork() {
  const uint32_t now = millis();
  if (!wifiStarted) {
    if (now < 500) return;
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);
    wifiStarted = true;
    if (saved.ssid[0]) connect(saved);
  }
  if (scanning) pollScan(now);
  const bool online = connected();
  if (online && !wasOnline) {
    const String tz = getenv("TZ");
    configTzTime(tz.c_str(), "pool.ntp.org", "time.cloudflare.com");
  }
  const char* expected = testingCredentials ? candidate.ssid : saved.ssid;
  if (online && connecting && WiFi.SSID() == expected) {
    connecting = false;
    if (testingCredentials) {
      saved = candidate;
      candidate = {};
      testingCredentials = false;
      if (!storeReady || wifiStore.putBytes("network", &saved, sizeof(saved)) != sizeof(saved)) {
        wifiMessage = "WiFi not saved";
      } else {
        wifiMessage = "Network saved";
      }
    }
  }
  if ((!online && wasOnline && !connecting) || (connecting && now - attemptStarted >= CONNECT_TIMEOUT)) {
    const bool failed = connecting;
    connecting = false;
    testingCredentials = false;
    candidate = {};
    WiFi.disconnect(false, false);
    lastDisconnect = now;
    wifiMessage = failed ? "Connection failed" : "WiFi disconnected";
  }
  if (!online && !scanning && view == NetworkView::Menu && !connecting &&
      saved.ssid[0] && now - lastDisconnect >= RETRY_DELAY) {
    connect(saved);
  }
  wasOnline = online;

  Response response{};
  if (requestPending && xQueueReceive(responses, &response, 0) == pdTRUE) {
    requestPending = false;
    lastRequest = response.error == ESP_OK && response.code > 0
                    ? "HTTPS " + String(response.code) : "HTTPS failed";
    requestMessage = "";
    Serial.println(lastRequest);
    if (response.error != ESP_OK) Serial.println(esp_err_to_name(response.error));
    if (response.preview[0]) Serial.println(response.preview);
  }
}

void drawNetwork() {
  if (view == NetworkView::Scan) {
    drawScan();
    return;
  }
  if (view == NetworkView::Password) {
    beginPage("WI-FI PASSWORD");
    String masked;
    for (size_t i = 0; i < min(password.length(), 12U); ++i) masked += '*';
    printLine(12, wifiMessage.isEmpty() ? masked + " (" + password.length() + ")" : wifiMessage);
    passwordKeys.draw();
    return;
  }
  if (view == NetworkView::Forget) {
    beginPage("FORGET WI-FI?");
    printLine(20, "Push erase saved WiFi");
    printLine(36, "Hold cancel");
    return;
  }
  beginPage("NETWORK");
  printLine(11, networkStatus());
  if (connected()) printLine(20, String(WiFi.RSSI()) + "dBm " + displayName(WiFi.SSID()));
  const char* labels[] = {"Scan Wi-Fi", "Test HTTPS", "Forget Wi-Fi"};
  for (int i = 0; i < 3; ++i) {
    printLine(29 + i * 8, String(i == menuRow ? "> " : "  ") + labels[i]);
  }
  const String status = !requestMessage.isEmpty() ? requestMessage : httpsStatus();
  printLine(55, wifiMessage.isEmpty() || menuRow == 1 ? status : wifiMessage);
}

void networkInput(Input input) {
  if (input == Input::Hold) {
    if (view == NetworkView::Menu) {
      openScreen(Screen::Desktop);
    } else {
      password = "";
      wifiMessage = "";
      view = view == NetworkView::Password ? NetworkView::Scan : NetworkView::Menu;
    }
    return;
  }
  if (view == NetworkView::Forget) {
    if (input == Input::Push) {
      forgetNetwork();
      view = NetworkView::Menu;
    }
    return;
  }
  if (view == NetworkView::Scan) {
    if (input == Input::Up) scanRow = max(0, scanRow - 1);
    if (input == Input::Down && networkCount) scanRow = min(static_cast<int>(networkCount) - 1, scanRow + 1);
    if (input == Input::Push && !scanning && networkCount) {
      selectedSsid = accessPoints[scanRow].ssid;
      if (accessPoints[scanRow].secured) {
        view = NetworkView::Password;
        passwordKeys = {};
        wifiMessage = "";
      } else {
        tryNetwork(selectedSsid, "");
      }
    }
    return;
  }
  if (view == NetworkView::Password) {
    wifiMessage = "";
    if (passwordKeys.handle(input, password, 64)) {
      bool valid = password.length() >= 8 && password.indexOf('\n') < 0;
      if (password.length() == 64) {
        for (size_t i = 0; i < password.length(); ++i) {
          if (!isxdigit(static_cast<unsigned char>(password[i]))) valid = false;
        }
      }
      if (valid) tryNetwork(selectedSsid, password);
      else wifiMessage = "Invalid password";
    }
    return;
  }
  if (input == Input::Up) menuRow = max(0, menuRow - 1);
  if (input == Input::Down) menuRow = min(2, menuRow + 1);
  if (input != Input::Push) return;
  if (menuRow == 0) startScan();
  if (menuRow == 1) requestMessage = requestHttps(CHECK_URL);
  if (menuRow == 2) view = NetworkView::Forget;
}
