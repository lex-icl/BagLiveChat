#include <LovyanGFX.hpp>
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <time.h>
#include <algorithm>
#include <cstring>
#include "secrets.h"
#include "certificates.h"
#include "shinonomeNano.h"

class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ILI9341 _panel_instance;
  lgfx::Bus_SPI       _bus_instance;

public:
  LGFX(void) {
    {
      auto cfg = _bus_instance.config();
      cfg.spi_host   = SPI2_HOST; 
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;  
      cfg.freq_read  = 16000000;
      cfg.pin_sclk   = 18;        
      cfg.pin_mosi   = 23;        
      cfg.pin_miso   = -1;        
      cfg.pin_dc     = 2;         
      _bus_instance.config(cfg);
      _panel_instance.setBus(&_bus_instance);
    }

    { 
      auto cfg = _panel_instance.config();
      cfg.pin_cs       = 15;      
      cfg.pin_rst      = 4;       
      cfg.pin_busy     = -1;
      cfg.panel_width  = 240;
      cfg.panel_height = 320;
      cfg.readable     = true;
      cfg.invert       = false;
      cfg.rgb_order    = false;
      _panel_instance.config(cfg);
    }

    setPanel(&_panel_instance);
  }
};

static LGFX lcd;

constexpr int MAX_MESSAGES = 20;
constexpr int MAX_TEXT_LENGTH = 200;

unsigned long pollingInterval = 5000;
unsigned long lastPoll = 0;

bool pollingEnabled = true;

int selectedMessage = 0;

struct Message {
    char id[21];
    char text[MAX_TEXT_LENGTH + 1];
    uint64_t createdAt;
};

Message messages[MAX_MESSAGES] = {};
int messageCount = 0;

const char* ssid = WIFI_SSID;
const char* password = WIFI_PASSWORD;

const char* firebaseURL =
    "https://ita-bag-default-rtdb.asia-southeast1.firebasedatabase.app"
    "/messages.json?orderBy=%22createdAt%22&limitToLast=20";

bool syncClock() {
    configTzTime(
        "PHT-8",
        "pool.ntp.org",
        "time.google.com"
    );

    struct tm timeinfo;

    if (!getLocalTime(&timeinfo, 15000)) {
        Serial.println("Clock synchronization failed!");
        return false;
    }

    Serial.println(&timeinfo, "%Y/%m/%d %H:%M:%S PHT");

    return true;
}

String idToken;
String refreshToken;
unsigned long tokenIssuedAt = 0;
unsigned long tokenLifetimeMs = 0;

bool signInDevice() {
    WiFiClientSecure client;
    client.setCACert(ROOT_CA);

    HTTPClient http;

    String url =
        "https://identitytoolkit.googleapis.com/v1/"
        "accounts:signInWithPassword?key=";

    url += FIREBASE_API_KEY;

    if (!http.begin(client, url)) {
        return false;
    }

    http.addHeader("Content-Type", "application/json");

    JsonDocument request;

    request["email"] = DEVICE_EMAIL;
    request["password"] = DEVICE_PASSWORD;
    request["returnSecureToken"] = true;

    String body;
    serializeJson(request, body);

    int httpCode = http.POST(body);

    Serial.print("Authentication status: ");
    Serial.println(httpCode);

    if (httpCode != 200) {
        http.end();
        return false;
    }

    String response = http.getString();
    http.end();

    JsonDocument doc;

    if (deserializeJson(doc, response)) {
        return false;
    }

    const char* token = doc["idToken"];
    const char* expiry = doc["expiresIn"];
    const char* refresh = doc["refreshToken"];

    if (!token || !expiry || !refresh) {
        return false;
    }

    unsigned long lifetime = strtoul(expiry, nullptr, 10);

    if (lifetime == 0) {
        return false;
    }

    idToken = token;
    refreshToken = refresh;
    tokenIssuedAt = millis();
    tokenLifetimeMs = lifetime * 1000UL;

    Serial.println("Authentication successful!");

    return true;
}

bool isValidMessage(const char* text, size_t length) {
    if (text == nullptr) {
        return false;
    }

    if (length == 0 || length > MAX_TEXT_LENGTH) {
        return false;
    }

    bool hasNonSpace = false;

    for (size_t i = 0; i < length; i++) {
        unsigned char c = text[i];

        if (c < 32 || c > 126) {
            return false;
        }

        if (c != ' ') {
            hasNonSpace = true;
        }
    }

    return hasNonSpace;
}

bool updateMessages(const JsonDocument& doc) {
    static Message incoming[MAX_MESSAGES];
    int incomingCount = 0;

    if (!doc.isNull() && !doc.is<JsonObjectConst>()) {
        return false;
    }

    for (JsonPairConst entry : doc.as<JsonObjectConst>()) {
        if (incomingCount >= MAX_MESSAGES) {
            break;
        }

        const char* id = entry.key().c_str();

        JsonString textValue =
            entry.value()["text"].as<JsonString>();

        const char* text = textValue.c_str();
        size_t textLength = textValue.size();

        if (!id || strlen(id) != 20) {
            continue;
        }

        if (!isValidMessage(text, textLength)) {
            continue;
        }

        if (!entry.value()["createdAt"].is<uint64_t>()) {
            continue;
        }

        Message& message = incoming[incomingCount];

        memcpy(message.id, id, 21);

        memcpy(message.text, text, textLength);
        message.text[textLength] = '\0';

        message.createdAt =
            entry.value()["createdAt"].as<uint64_t>();

        incomingCount++;
    }

    std::sort(
        incoming,
        incoming + incomingCount,
        [](const Message& a, const Message& b) {
            if (a.createdAt == b.createdAt) {
                return strcmp(a.id, b.id) > 0;
            }

            return a.createdAt > b.createdAt;
        }
    );

    memcpy(
        messages,
        incoming,
        incomingCount * sizeof(Message)
    );

    messageCount = incomingCount;

    return true;
}

void fetchMessage() {
    WiFiClientSecure client;
    client.setCACert(ROOT_CA);

    HTTPClient http;

    String url = firebaseURL;
    url += "&auth=";
    url += idToken;

    if (!http.begin(client, url)) {
        Serial.println("HTTP initialization failed");
        return;
    }

    int httpCode = http.GET();
    if (httpCode == 401) {
        idToken = "";
    }

    Serial.print("HTTP status: ");
    Serial.println(httpCode);

    if (httpCode == 200) {
        String payload = http.getString();

        JsonDocument doc;
        DeserializationError error = deserializeJson(doc, payload);

        if (!error) {
            if (updateMessages(doc)) {
                Serial.println("Message collection updated!");
            } else {
                Serial.println("Invalid message collection!");
            }
        } else {
            Serial.print("JSON parsing failed: ");
            Serial.println(error.c_str());
        }
    }

    http.end();
}

const Message* getMessage(int index) {
    if (index < 0 || index >= messageCount) {
        return nullptr;
    }

    return &messages[index];
}

void printMessages() {
    Serial.println("\n===== MESSAGE HISTORY =====");

    Serial.print("Stored messages: ");
    Serial.println(messageCount);

    for (int i = 0; i < messageCount; i++) {
        Serial.print("[");
        Serial.print(i);
        Serial.print("] ");

        Serial.println(messages[i].text);
    }

    Serial.println("===========================\n");

    updateTFTsetupLine(3, "Message created at: ", startX);
    updateTFTsetupLine(3, "Message created at:", startX + lcd.textWidth("Message created at: "));
}

bool refreshIdToken() {
    if (refreshToken.isEmpty()) {
        return false;
    }

    WiFiClientSecure client;
    client.setCACert(ROOT_CA);

    HTTPClient http;

    String url =
        "https://securetoken.googleapis.com/v1/token?key=";

    url += FIREBASE_API_KEY;

    if (!http.begin(client, url)) {
        return false;
    }

    http.addHeader(
        "Content-Type",
        "application/x-www-form-urlencoded"
    );

    String body = "grant_type=refresh_token&refresh_token=";
    body += refreshToken;

    int httpCode = http.POST(body);

    Serial.print("Token refresh status: ");
    Serial.println(httpCode);

    if (httpCode != 200) {
        http.end();
        return false;
    }

    String response = http.getString();
    http.end();

    JsonDocument doc;

    if (deserializeJson(doc, response)) {
        return false;
    }

    const char* token = doc["id_token"];
    const char* refresh = doc["refresh_token"];
    const char* expiry = doc["expires_in"];

    if (!token || !refresh || !expiry) {
        return false;
    }

    unsigned long lifetime = strtoul(expiry, nullptr, 10);

    if (lifetime == 0) {
        return false;
    }

    idToken = token;
    refreshToken = refresh;

    tokenIssuedAt = millis();
    tokenLifetimeMs = lifetime * 1000UL;

    Serial.println("Token renewed successfully!");
    updateTFTsetupLine(1, "Auth token", startX);
    updateTFTsetupLine(2, "renewed! :D", startX);

    return true;
}

bool tokenNeedsRenewal() {
    if (idToken.isEmpty()) {
        return true;
    }

    if (tokenLifetimeMs <= 180000UL) {
        return true;
    }

    unsigned long elapsed = millis() - tokenIssuedAt;

    return elapsed >= tokenLifetimeMs - 180000UL;
}

int startupLineHeight;
int startX = 95;
int startY = 10;

void setupTFT(){
    lcd.init();
    lcd.setRotation(0);
    lcd.setBrightness(150);
    lcd.setColorDepth(24);
    lcd.fillScreen(TFT_BLACK);
    lcd.setTextColor(TFT_WHITE, TFT_BLACK);
    drawHeader();
    wifiStatusHeader();
}

void updateTFTsetupLine(int line, const char* newText, int startOfX) {
    int y = startY + startupLineHeight * line;
    
    lcd.fillRect(startOfX, y, lcd.width() - startOfX, lcd.fontHeight(), TFT_BLACK);
    lcd.drawString(newText, startOfX, y);
}

void drawHeader(){
    lcd.setTextSize(1.4);
    startupLineHeight = lcd.fontHeight();

    lcd.drawString("================", startX, startY);
    updateTFTsetupLine(1, "", startX);
    updateTFTsetupLine(2, "", startX);
    lcd.drawString("================", startX, startY + startupLineHeight * 3);

    lcd.setClipRect(10, 10, 75, 75);
    lcd.drawJpg(nanoJPG, sizeof(nanoJPG), 10, 10);
    lcd.clearClipRect();
}

void wifiStatusHeader(){
    if (WiFi.status() == WL_CONNECTED){
        updateTFTsetupLine(1, "   Wifi is", startX);
        updateTFTsetupLine(2, "   Connected!", startX);
    } else
    {
        updateTFTsetupLine(1, "   Wifi is", startX);
        updateTFTsetupLine(2, "NOT Connected!", startX);
    }
}

char* selectedMessageDate() {
    char* date;
    messages[selectedMessage].createdAt;
    // then do some logic here
    return date;
}

char* isPollingEnabled() {
    if (pollingEnabled)
        return "True";
    else
        return "False";
}

void currentStatusHeader(){
    std::string msgIndex = "Message %c/20", messages[selectedMessage].id;
    std::string pollInterval = "Polling Interval: %d", pollingInterval;
    std::string statusHeaderString1 = msgIndex + " | " + pollInterval;
    const char* statusHeader1 = statusHeaderString1.c_str();

    std::string msgDate = "%s", selectedMessageDate();
    std::string pollingState = "Polling?: %s", pollingEnabled();
    std::string statusHeaderString2 = msgIndex + " | " + pollInterval;
    const char* statusHeader2 = statusHeaderString2.c_str();
    
    lcd.setTextSize(1.2);
    updateTFTsetupLine(2, statusHeader1, startX);
    updateTFTsetupLine(2, statusHeader2, startX);
}

void setup() {

    Serial.begin(115200);

    WiFi.setAutoReconnect(true);
    WiFi.begin(ssid, password);

    Serial.print("Connecting to WiFi");
    setupTFT();
    updateTFTsetupLine(1, "  Trying to", startX);
    updateTFTsetupLine(2, "  connect", startX);
    int dotStart = startX + lcd.textWidth("  connect");
    int dots = 0;
    const char* dotFrames[] = {"", ".", "..", "..."};
    
    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");

        if (dots < 4)
        {
            updateTFTsetupLine(2, dotFrames[dots], dotStart);
            dots = (dots + 1) % 4;
        }

    }

    Serial.println("\nWiFi connected!");
    updateTFTsetupLine(1, "   Wifi is", startX);
    updateTFTsetupLine(2, "   Connected!", startX);
    
    while (!syncClock()) {
    delay(5000);
    }

    while (!signInDevice()) {
    Serial.println("Retrying authentication...");
    updateTFTsetupLine(1, "Retrying", startX);
    updateTFTsetupLine(2, "auth...", startX);
    delay(5000);
    }

}

void olderMessage() {
    if (selectedMessage + 1 < messageCount) {
        selectedMessage++;
    }
}

void newerMessage() {
    if (selectedMessage > 0) {
        selectedMessage--;
    }
}

void togglePolling() {
    pollingEnabled = !pollingEnabled;

    if (pollingEnabled) {
        selectedMessage = 0;
        lastPoll = millis() - pollingInterval;
    }
}

void loop() {
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("yo WiFi's disconnected. Waiting...");
        updateTFTsetupLine(1, "  wifi's gone!", startX);
        updateTFTsetupLine(2, "   waiting...", startX);
        delay(5000);
        return;
    }

    if (tokenNeedsRenewal()) {
        Serial.println("hold on im renewing thr authentication token real quick...");
        updateTFTsetupLine(1, "renewing the", startX);
        updateTFTsetupLine(2, "auth token...", startX);

        if (!refreshIdToken()) {
            Serial.println("Grr refresh failed. agh, signing in again...");
            updateTFTsetupLine(1, "refresh failed!", startX);
            updateTFTsetupLine(2, "trying again...", startX);

            if (!signInDevice()) {
                Serial.println("Authentication frickin failed.");
                updateTFTsetupLine(1, "auth frickin", startX);
                updateTFTsetupLine(2, "failed! D:", startX);
                delay(10000);
                return;
            }
        }
    }

    unsigned long now = millis();

    if (pollingEnabled &&
        now - lastPoll >= pollingInterval) {

        lastPoll = now;

        fetchMessage();
        printMessages();
    }
}