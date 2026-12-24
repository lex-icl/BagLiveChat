#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <time.h>
#include "secrets.h"
#include "certificates.h"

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

    Serial.print("HTTP status: ");
    Serial.println(httpCode);

    if (httpCode == 200) {
        String payload = http.getString();

        JsonDocument doc;
        DeserializationError error = deserializeJson(doc, payload);

        if (!error) {
            for (JsonPair entry : doc.as<JsonObject>()) {
                const char* text = entry.value()["text"];

                if (text != nullptr) {
                    Serial.print("Message: ");
                    Serial.println(text);
                }
            }
        } else {
            Serial.println("JSON parsing failed");
        }
    }

    http.end();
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

struct Message {
    char id[21];
    char text[201];
    uint64_t createdAt;
};

Message messages[20];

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

    fetchMessage();

    delay(5000);
}