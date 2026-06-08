#include <Arduino.h>
#include <WiFi.h>
#include "secrets.h"

WiFiServer server(80);

void setup()
{
    Serial.begin(115200);
    delay(2000);
    Serial.println();
    Serial.println("Booting Opta AP test");

    IPAddress serverIp = IPAddress(192, 168, 2, 1);
    WiFi.config(serverIp);

    uint8_t isListening = WiFi.beginAP(NETWORK_SSID, NETWORK_PASSWORD) == WL_AP_LISTENING;
    if (!isListening)
    {
        Serial.println("AP start failed");
        digitalWrite(LEDR, HIGH);
        while (1)
            ;
    }

    Serial.println("AP started");
    Serial.print("AP IP: ");
    Serial.println(serverIp);

    digitalWrite(LEDB, HIGH);
    server.begin();
    Serial.println("HTTP server started");
}

void loop()
{
    uint8_t status = WiFi.status();
    static uint8_t lastStatus = 255;

    if (status != lastStatus)
    {
        Serial.print("WiFi status changed: ");
        Serial.println(status);
        lastStatus = status;
    }

    if (status == WL_AP_CONNECTED)
    {
        WiFiClient client = server.available();

        if (client)
        {
            Serial.println("Client object received");

            if (client.connected())
            {
                Serial.print("Client connected from ");
                Serial.println(client.remoteIP());

                while (client.available())
                {
                    char c = client.read();
                    Serial.write(c);
                }

                client.println("HTTP/1.1 200 OK");
                client.println("Content-Type: text/html; charset=utf-8");
                client.println("Connection: close");
                client.println();
                client.println("<!doctype html><html><head><title>Opta AP test</title></head><body><h1>You are connected to the Opta</h1><p>It served this page from AP mode.</p></body></html>");
                client.flush();
                delay(100);
            }

            client.stop();
            Serial.println("Client closed");
        }
    }
}
