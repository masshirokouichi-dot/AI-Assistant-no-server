#include "wifiTask.h"

#include <Preferences.h>
#include <WebServer.h>
#include <cstring>

namespace {
constexpr char setupSsid[] = "AI-Assistant-Setup";
constexpr char setupPassword[] = "esp32setup";
constexpr char networkKey[] = "network";
constexpr unsigned long connectTimeoutMs = 15000;
// AP を閉じる前にブラウザーが完了表示を取得する時間を設ける。
constexpr unsigned long showSuccessMs = 3000;

// SSID とパスワードは一組として NVS に保存する。
// Wi-Fi の最大長に、C 文字列の終端用の 1 バイトを加える。
struct WifiCredentials {
  char ssid[33];
  char password[65];
};

// 接続待ち、失敗、完了を別々に表示する。
enum class SetupState {
  ready,
  invalidInput,
  connecting,
  connectionFailed,
  storageFailed,
  connected
};

void sendSetupPage(WebServer& server, SetupState state, int status = 200) {
  String page = R"HTML(<!doctype html><html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Wi-Fi 配网</title>
<style>
body{font:1rem system-ui,sans-serif;max-width:28rem;margin:3rem auto;padding:0 1rem}
label{display:block;margin-top:1rem}input,button{box-sizing:border-box;width:100%;font:inherit;padding:.65rem}
button{margin-top:1.25rem}p{line-height:1.5}
</style>)HTML";
  if (state == SetupState::connecting) {
    // 送信後は GET で状態を確認し、フォームを再送信しない。
    page += R"HTML(<meta http-equiv="refresh" content="1;url=/">)HTML";
  }
  page += "</head><body><h1>Wi-Fi 配网</h1>";
  switch (state) {
    case SetupState::invalidInput:
      page += "<p>请检查 Wi-Fi 名称和密码的长度。</p>";
      break;
    case SetupState::connecting:
      page += "<p>正在连接 Wi-Fi，请稍候。</p>";
      break;
    case SetupState::connectionFailed:
      page += "<p>连接失败，请检查 Wi-Fi 名称和密码后重试。</p>";
      break;
    case SetupState::storageFailed:
      page += "<p>无法保存 Wi-Fi 配置，请重试。</p>";
      break;
    case SetupState::connected:
      page += "<p>Wi-Fi 已连接，配网热点即将关闭。</p>";
      break;
    case SetupState::ready:
      break;
  }
  if (state != SetupState::connecting && state != SetupState::connected) {
    page += R"HTML(<form method="post" action="/wifi">
<label>Wi-Fi 名称<input name="ssid" maxlength="32" required></label>
<label>Wi-Fi 密码<input name="password" type="password" maxlength="64"></label>
<button type="submit">连接</button></form>)HTML";
  }
  page += "</body></html>";
  // 更新時は常に現在の接続状態を返す。
  server.sendHeader("Cache-Control", "no-store");
  server.send(status, "text/html; charset=utf-8", page);
}

bool connectSavedWifi(Preferences& settings) {
  // 未設定または読み取れないデータは使用しない。
  WifiCredentials saved{};
  if (!settings.isKey(networkKey) ||
      settings.getBytes(networkKey, &saved, sizeof(saved)) != sizeof(saved) ||
      !saved.ssid[0] || saved.ssid[sizeof(saved.ssid) - 1] || saved.password[sizeof(saved.password) - 1]) {
    return false;
  }

  // 保存済みの接続先が使えないときは、起動時に再設定できるようにする。
  WiFi.mode(WIFI_STA);
  WiFi.begin(saved.ssid, saved.password);
  const unsigned long startedAt = millis();
  while (millis() - startedAt < connectTimeoutMs) {
    if (WiFi.status() == WL_CONNECTED) {
      return true;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }

  WiFi.disconnect();
  Serial.println("Could not connect to saved Wi-Fi; starting setup.");
  return false;
}

bool provisionWifi(Preferences& settings) {
  // 接続を試している間も、携帯端末から設定ページを開けるよう AP を維持する。
  if (!WiFi.mode(WIFI_AP_STA) || !WiFi.softAP(setupSsid, setupPassword)) {
    Serial.println("Could not start Wi-Fi setup hotspot.");
    return false;
  }

  const IPAddress setupIp = WiFi.softAPIP();
  Serial.printf("Wi-Fi setup hotspot: %s\n", setupSsid);
  Serial.print("Wi-Fi setup page: http://");
  Serial.println(setupIp);

  // 設定ページは AP 側のアドレスだけで待ち受ける。
  WebServer server(setupIp);
  WifiCredentials pending{};
  SetupState state = SetupState::ready;
  unsigned long stateStartedAt = 0;

  server.on("/", HTTP_GET, [&] {
    sendSetupPage(server, state);
  });
  server.on("/wifi", HTTP_POST, [&] {
    // 二重送信で接続先を上書きしない。
    if (state == SetupState::connecting || state == SetupState::connected) {
      sendSetupPage(server, state);
      return;
    }

    const String ssid = server.arg("ssid");
    const String password = server.arg("password");
    // SSID の上限は文字数ではなくバイト数で判定する。
    if (ssid.isEmpty() || ssid.length() >= sizeof(pending.ssid) ||
        password.length() >= sizeof(pending.password) || !server.hasArg("password") ||
        std::strlen(ssid.c_str()) != ssid.length() || std::strlen(password.c_str()) != password.length()) {
      sendSetupPage(server, SetupState::invalidInput, 400);
      return;
    }

    pending = {};
    ssid.toCharArray(pending.ssid, sizeof(pending.ssid));
    password.toCharArray(pending.password, sizeof(pending.password));
    state = SetupState::connecting;
    // STA の接続で無線チャンネルが変わる前にブラウザーへ応答する。
    sendSetupPage(server, state, 202);
    WiFi.begin(pending.ssid, pending.password);
    stateStartedAt = millis();
  });
  server.begin();

  // HTTP 処理と Wi-Fi の状態確認は同じタスクで行う。
  while (state != SetupState::connected || millis() - stateStartedAt < showSuccessMs) {
    server.handleClient();
    if (state == SetupState::connecting) {
      // Arduino-ESP32 は STA が IP アドレスを取得してから WL_CONNECTED を返す。
      if (WiFi.status() == WL_CONNECTED) {
        // 接続に成功した設定だけを保存し、以前の設定を置き換える。
        if (settings.putBytes(networkKey, &pending, sizeof(pending)) == sizeof(pending)) {
          state = SetupState::connected;
          stateStartedAt = millis();
        } else {
          WiFi.disconnect();
          state = SetupState::storageFailed;
          Serial.println("Could not save Wi-Fi configuration to NVS.");
        }
      } else if (millis() - stateStartedAt >= connectTimeoutMs) {
        // タイムアウト後も AP を残し、入力をやり直せるようにする。
        WiFi.disconnect();
        state = SetupState::connectionFailed;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }

  // 接続完了をページに表示してから、AP だけを停止して STA を残す。
  server.stop();
  return WiFi.mode(WIFI_STA);
}
}

void wifiTask(void*) {
  bool configured;
  {
    Preferences settings;
    // 対話 ID とは別の名前空間を使う。
    settings.begin("wifi", false);
    // 未確認の接続先を Wi-Fi ドライバーが Flash に保存しないようにする。
    WiFi.persistent(false);
    WiFi.setAutoReconnect(false);
    configured = connectSavedWifi(settings) || provisionWifi(settings);
  }
  if (!configured) {
    vTaskDelete(nullptr);
    return;
  }

  // 設定済みのネットワークへ、通常動作中は自動で再接続する。
  WiFi.setAutoReconnect(true);
  bool connected = false;
  // Wi-Fi 設定後も従来どおり接続状態の変化をシリアルへ出力する。
  while (true) {
    const bool online = WiFi.status() == WL_CONNECTED;
    if (online && !connected) {
      Serial.print("Wi-Fi connected: ");
      Serial.println(WiFi.localIP());
    } else if (!online && connected) {
      Serial.println("Wi-Fi disconnected.");
    }
    connected = online;
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}
