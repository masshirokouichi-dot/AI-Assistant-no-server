#include "wifiTask.h"
#include "../ledTask/ledTask.h"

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

// BOOT は起動後に GPIO0 の入力として使う。
constexpr int bootButtonPin = 0;
constexpr unsigned long bootHoldMs = 3000;

class SetupButton {
 public:
  bool triggered() {
    // 一度離してから次の長押しを受け付ける。
    if (digitalRead(bootButtonPin) == HIGH) {
      armed = true;
      pressing = false;
      return false;
    }
    if (!armed) {
      return false;
    }

    // 押し始めを記録し、短い押下では設定を開始しない。
    const unsigned long now = millis();
    if (!pressing) {
      pressing = true;
      pressedAt = now;
    }
    if (now - pressedAt < bootHoldMs) {
      return false;
    }

    // 設定完了時に押し続けていても、同じ押下で再び開かない。
    armed = false;
    return true;
  }

 private:
  bool armed = false;
  bool pressing = false;
  unsigned long pressedAt = 0;
};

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
  String page = R"HTML(<!doctype html><html lang="ja"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Wi-Fi 設定</title>
<style>
body{font:1rem system-ui,sans-serif;max-width:28rem;margin:3rem auto;padding:0 1rem}
label{display:block;margin-top:1rem}input,button{box-sizing:border-box;width:100%;font:inherit;padding:.65rem}
button{margin-top:1.25rem}p{line-height:1.5}
</style>)HTML";
  if (state == SetupState::connecting) {
    // 送信後は GET で状態を確認し、フォームを再送信しない。
    page += R"HTML(<meta http-equiv="refresh" content="1;url=/">)HTML";
  }
  page += "</head><body><h1>Wi-Fi 設定</h1>";
  switch (state) {
    case SetupState::invalidInput:
      page += "<p>SSID とパスワードの長さを確認してください。</p>";
      break;
    case SetupState::connecting:
      page += "<p>Wi-Fi に接続しています。しばらくお待ちください。</p>";
      break;
    case SetupState::connectionFailed:
      page += "<p>Wi-Fi に接続できませんでした。SSID とパスワードを確認して、もう一度お試しください。</p>";
      break;
    case SetupState::storageFailed:
      page += "<p>Wi-Fi 設定を保存できませんでした。もう一度お試しください。</p>";
      break;
    case SetupState::connected:
      page += "<p>Wi-Fi に接続しました。設定用アクセスポイントはまもなく停止します。</p>";
      break;
    case SetupState::ready:
      break;
  }
  if (state != SetupState::connecting && state != SetupState::connected) {
    page += R"HTML(<form method="post" action="/wifi">
<label>Wi-Fi 名（SSID）<input name="ssid" maxlength="32" required></label>
<label>Wi-Fi パスワード<input name="password" type="password" maxlength="64"></label>
<button type="submit">接続</button></form>)HTML";
  }
  page += "</body></html>";
  // 更新時は常に現在の接続状態を返す。
  server.sendHeader("Cache-Control", "no-store");
  server.send(status, "text/html; charset=utf-8", page);
}

bool connectSavedWifi(Preferences& settings, SetupButton& button) {
  // 未設定または読み取れないデータは使用しない。
  WifiCredentials saved{};
  if (!settings.isKey(networkKey) ||
      settings.getBytes(networkKey, &saved, sizeof(saved)) != sizeof(saved) ||
      !saved.ssid[0] || saved.ssid[sizeof(saved.ssid) - 1] || saved.password[sizeof(saved.password) - 1]) {
    return false;
  }

  // 保存済みの Wi-Fi への接続を待つ間は、赤色で点滅する。
  setWifiLedState(WifiLedState::connecting);
  WiFi.mode(WIFI_STA);
  WiFi.begin(saved.ssid, saved.password);
  const unsigned long startedAt = millis();
  while (millis() - startedAt < connectTimeoutMs) {
    // 起動直後に接続を待っている間も手動で設定を開始できる。
    if (button.triggered()) {
      WiFi.disconnect();
      return false;
    }
    if (WiFi.status() == WL_CONNECTED) {
      return true;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }

  WiFi.disconnect();
  Serial.println("Could not connect to saved Wi-Fi.");
  return false;
}

bool provisionWifi(Preferences& settings) {
  // 接続を試している間も、携帯端末から設定ページを開けるよう AP を維持する。
  if (!WiFi.mode(WIFI_AP_STA) || !WiFi.softAP(setupSsid, setupPassword)) {
    Serial.println("Could not start Wi-Fi setup hotspot.");
    return false;
  }

  // AP が起動してから設定中の表示を開始する。
  setWifiLedState(WifiLedState::provisioning);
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

bool connectOrProvision(SetupButton& button, bool reconfigure) {
  Preferences settings;
  // 対話 ID とは別の名前空間を使う。
  settings.begin("wifi", false);
  WiFi.setAutoReconnect(false);

  if (!reconfigure) {
    return connectSavedWifi(settings, button) || provisionWifi(settings);
  }

  // 以前の接続を切るが、NVS の設定は新しい接続の成功まで残す。
  WiFi.disconnect();
  // AP を開始できなかった場合は、保存済みの接続に戻る。
  return provisionWifi(settings) || connectSavedWifi(settings, button);
}

void waitForReconfiguration(SetupButton& button) {
  bool connected = false;
  // Wi-Fi の接続状態を通知しながら BOOT を監視する。
  while (!button.triggered()) {
    const bool online = WiFi.status() == WL_CONNECTED;
    setWifiLedState(online ? WifiLedState::normal : WifiLedState::connecting);
    if (online && !connected) {
      Serial.print("Wi-Fi connected: ");
      Serial.println(WiFi.localIP());
    } else if (!online && connected) {
      Serial.println("Wi-Fi disconnected.");
    }
    connected = online;
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
}

void wifiTask(void*) {
  pinMode(bootButtonPin, INPUT_PULLUP);
  // 未確認の接続先を Wi-Fi ドライバーが Flash に保存しないようにする。
  WiFi.persistent(false);
  SetupButton button;
  bool reconfigure = false;
  while (connectOrProvision(button, reconfigure)) {
    // 通常動作中は設定済みのネットワークへ自動で再接続する。
    WiFi.setAutoReconnect(true);
    waitForReconfiguration(button);
    reconfigure = true;
  }

  // 接続処理を終了したら Wi-Fi の点滅を解除する。
  setWifiLedState(WifiLedState::normal);
  vTaskDelete(nullptr);
}
