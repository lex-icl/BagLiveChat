#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <time.h>
#include <Arduino.h>
#include <algorithm>
#include <cstring>
#include "secrets.h"
#include "certificates.h"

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
    configTime(0, 0, "pool.ntp.org", "time.google.com");

    struct tm timeinfo;

    if (!getLocalTime(&timeinfo, 15000)) {
        Serial.println("Clock synchronization failed!");
        return false;
    }

    Serial.println(&timeinfo, "%Y-%m-%d %H:%M:%S UTC");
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

void setup() {
    Serial.begin(115200);

    WiFi.setAutoReconnect(true);
    WiFi.begin(ssid, password);

    Serial.print("Connecting to WiFi");

    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");
    }

    Serial.println("\nWiFi connected!");
    Serial.println(WiFi.localIP());
    
    while (!syncClock()) {
    delay(5000);
    }

    while (!signInDevice()) {
    Serial.println("Retrying authentication...");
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
        delay(5000);
        return;
    }

    if (tokenNeedsRenewal()) {
        Serial.println("hold on im renewing thr authentication token real quick...");

        if (!refreshIdToken()) {
            Serial.println("Grr refresh failed. agh, signing in again...");

            if (!signInDevice()) {
                Serial.println("Authentication frickin failed.");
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