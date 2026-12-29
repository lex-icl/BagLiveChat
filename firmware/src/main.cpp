#include <LovyanGFX.hpp>
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <time.h>
#include <algorithm>
#include <cstring>
#include <string>
#include "secrets.h"
#include "certificates.h"
#include "shinonomeNano.h"

int startupLineHeight;
int startX = 95;
int startY = 10;
void updateTFTsetupLine(int line, const char* newText, int startOfX);
void drawHeader();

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

        if ((c < 32 && c != '\n' && c != '\r') || c > 126) {
            return false;
        }

        if (c != ' ' && c != '\n' && c != '\r') {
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

    if (messageCount == 0) {
        selectedMessage = 0;
    } else if (selectedMessage >= messageCount) {
        selectedMessage = messageCount - 1;
    }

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

void printSerialMessages() {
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

}

void printMessages(){
    
    int x = 10;
    int y = startY + startupLineHeight * 9;

    int messageWidth = lcd.width() - x;
    int messageHeight = lcd.height() - y;

    lcd.setClipRect(x, y, messageWidth, messageHeight);
    lcd.setTextWrap(true);

    lcd.fillRect(x, y, messageWidth, messageHeight, TFT_BLACK);

    if (messageCount > 0){
        const char* text = messages[selectedMessage].text;

        for (int size = 30; size >= 5; size--) {

            float fontSize = size / 10.0;

            lcd.fillRect(x, y, messageWidth, messageHeight, TFT_BLACK);

            lcd.setTextSize(fontSize);
            lcd.setCursor(x, y);

            lcd.setTextColor(TFT_BLACK);
            lcd.print(text);

            int usedHeight =
                lcd.getCursorY() - y + lcd.fontHeight();

            if (usedHeight <= messageHeight) {
                break;
            }
        }

        lcd.setCursor(x, y);
        lcd.fillRect(x, y, messageWidth, messageHeight, TFT_BLACK);
        lcd.setTextColor(TFT_WHITE);
        lcd.print(text);
        lcd.clearClipRect();
        lcd.setTextWrap(false);
        return;
    } else {
        lcd.setTextSize(2);
        lcd.setCursor(x, y);
        lcd.print("No messages yet,,,,,,,, (._.)");

        lcd.clearClipRect();
        lcd.setTextWrap(false);
        return;
    }

    lcd.clearClipRect();
    lcd.setTextWrap(false);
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

    lcd.setClipRect(10, 17, 75, 75);
    lcd.drawJpg(nanoJPG, sizeof(nanoJPG), 10, 17);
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

std::string selectedMessageDate() {

    if (messageCount == 0)
        return "No messages yet"; // hehe look im cool cuz there's no brackets for one liners, heh.,,,, (._.)...

    if (selectedMessage < 0 || selectedMessage >= messageCount)
        return "Invalid selection"; // and this one too! I guess....

    time_t timestamp = messages[selectedMessage].createdAt / 1000ULL;

    struct tm timeinfo;

    if (localtime_r(&timestamp, &timeinfo) == nullptr) {
        return "Date unavailable";
    }
                            // I realllyyy gotta finish cs50 and do Modern C chapters.... and cpp too ig...
    char date[32];

    strftime(
        date,
        sizeof(date),
        "%Y/%m/%d %H%MH",
        &timeinfo
    );

    return std::string(date);
}

void currentStatusHeader(){
        std::string msgDate;
        std::string msgIndex;
        std::string pollInterval;
        std::string pollingState;

    if (messageCount > 0){
        msgIndex = "Message " + std::to_string(selectedMessage + 1) + "/20";
        pollInterval = "";

        if (!(pollingInterval % 1000 == 0))
            pollInterval = "Polling Interval: " + std::to_string(pollingInterval) + "ms"; // cpp seems like it'd be easier cuz if I had to concatenate strings in C, ohh myy that'd be annoyign! but would be a fun exercise though!
        else
            pollInterval = "Polling Interval: " + std::to_string(pollingInterval/1000) + "s";

            // oki the ifelse one liner without any brackets here does look a bit weird and hard to parse... im keeping it :P

        msgDate = selectedMessageDate();
        pollingState = pollingEnabled ? "Polling: Active" : "Polling: Paused"; // this makes me wanna learn cpp a bit, i like the syntax, all I've known is C from cs50 brueh
    } else {
        std::string msgDate =  "";
        std::string msgIndex = "   No messages";  // oka this is just if there's no messages
        std::string pollInterval = " available yet...";
        std::string pollingState = "";   
    }
    
    lcd.setTextSize(1);
    const char* statusHeader1 = msgDate.c_str();
    const char* statusHeader2 = msgIndex.c_str();
    const char* statusHeader3 = pollInterval.c_str();
    const char* statusHeader4 = pollingState.c_str();
    updateTFTsetupLine(4, statusHeader1, startX);
    updateTFTsetupLine(5, statusHeader2, startX);
    updateTFTsetupLine(6, statusHeader3, startX);
    updateTFTsetupLine(7, statusHeader4, startX);
}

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
    int dotsSecret = 0;
    const char* dotFrames[] = {"", ".", "..", "..."};
    
    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");
        updateTFTsetupLine(1, "  Trying to", startX);
        updateTFTsetupLine(2, "  connect", startX);

        if (dots < 4)
        {
            updateTFTsetupLine(2, dotFrames[dots], dotStart);
            dots = (dots + 1) % 4;

            if (((dots + 1) % 4) == 0){
                dotsSecret++;
            }

            if (dotsSecret == 8){
                updateTFTsetupLine(1, "IM TRYING TO", startX);
                updateTFTsetupLine(2, "CONNECT OKAUY", startX);
            }

            if (dotsSecret == 14){
                updateTFTsetupLine(1, "smth's gotta", startX);
                updateTFTsetupLine(2, "be wrong here..", startX);
            }

            if (dotsSecret == 18){
                updateTFTsetupLine(1, "YO RESET UR", startX);
                updateTFTsetupLine(2, "WIFI MAYBE..", startX);
                dotsSecret = 0;
            }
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
        printSerialMessages(); // serial monitor output!
        printMessages();
        currentStatusHeader();
    }
}