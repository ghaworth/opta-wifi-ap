/**
 * OptaWiFiAP.ino  -  bench-test harness for the heat-pump web UI project
 *
 * Proves both directions of the read/write loop over plain HTTP on an
 * isolated WiFi access point:
 *
 *   WRITE: browser button  ->  POST /toggle  ->  Opta sets STATUS_LED
 *   READ : physical button ->  Opta flips statusFlag  ->  browser sees it
 *          on its next GET /status poll
 *
 * No real heat-pump IO is touched. The only hardware exercised is the
 * onboard status LED and the user button, both harmless dev peripherals,
 * so this stays inside the bench-harness safety boundary.
 *
 * Board: Finder Opta WiFi (arduino:mbed_opta:opta)
 * Built via arduino-cli on macOS.
 */

#include <WiFi.h>
#include "secrets.h"   // defines NETWORK_SSID and NETWORK_PASSWORD

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

// AP static IP. The browser reaches the UI at http://192.168.2.1/
const IPAddress AP_IP(192, 168, 2, 1);

WiFiServer server(80);

// LED under test. LED_D0 is one of the four green STATUS LEDs and exists on
// every Opta variant, so it gives an unambiguous result on a first run.
// To use the LED above the user button instead (WiFi variant only), change
// this single line to:  #define STATUS_LED LED_USER
#define STATUS_LED LED_D0

// Debounce window for the physical button, in milliseconds.
const unsigned long DEBOUNCE_MS = 50;

// Read timeout for a single HTTP request, so a stalled client cannot hang
// the loop and starve button polling indefinitely.
const unsigned long HTTP_TIMEOUT_MS = 1000;

// ---------------------------------------------------------------------------
// Data model  -  the abstract contract, independent of transport and IO
// ---------------------------------------------------------------------------
// Two fields now; this is the toy stand-in for the future heat-pump model
// (statuses, error log, IO states, override commands). HTTP is one rendering
// of this model; a Modbus interface, if ever added, would be a second.

bool ledState    = false;   // commanded by the browser, drives STATUS_LED
bool statusFlag  = false;   // driven by the physical user button

// ---------------------------------------------------------------------------
// IO layer  -  reflects the data model to and from hardware
// ---------------------------------------------------------------------------

// Debounce bookkeeping for BTN_USER.
int           lastReading      = HIGH;   // BTN_USER idles HIGH (internal pull-up)
int           buttonStable     = HIGH;
unsigned long lastDebounceTime = 0;

void applyOutputs() {
  digitalWrite(STATUS_LED, ledState ? HIGH : LOW);
}

void pollInputs() {
  int reading = digitalRead(BTN_USER);

  if (reading != lastReading) {
    lastDebounceTime = millis();
  }

  if ((millis() - lastDebounceTime) > DEBOUNCE_MS) {
    if (reading != buttonStable) {
      buttonStable = reading;
      // Toggle on a confirmed press (HIGH -> LOW transition).
      if (buttonStable == LOW) {
        statusFlag = !statusFlag;
      }
    }
  }

  lastReading = reading;
}

// ---------------------------------------------------------------------------
// HTTP layer  -  renders the data model to the browser
// ---------------------------------------------------------------------------

// Minimal UI. Polls /status every 500ms; the button POSTs /toggle.
const char PAGE[] = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>Opta bench test</title>
  <style>
    body { font-family: sans-serif; margin: 2rem; }
    .row { margin: 0.5rem 0; font-size: 1.2rem; }
    .val { font-weight: bold; }
    button { font-size: 1.1rem; padding: 0.5rem 1rem; margin-top: 1rem; }
  </style>
</head>
<body>
  <h2>Opta bench test</h2>
  <div class="row">LED (browser commanded): <span id="led" class="val">?</span></div>
  <div class="row">Status (Opta button): <span id="status" class="val">?</span></div>
  <button onclick="toggle()">Toggle LED</button>
  <script>
    async function refresh() {
      try {
        const r = await fetch('/status');
        const s = await r.json();
        document.getElementById('led').textContent = s.led ? 'ON' : 'OFF';
        document.getElementById('status').textContent = s.status ? 'ON' : 'OFF';
      } catch (e) { /* ignore a dropped poll */ }
    }
    async function toggle() {
      const r = await fetch('/toggle', { method: 'POST' });
      const s = await r.json();
      document.getElementById('led').textContent = s.led ? 'ON' : 'OFF';
    }
    setInterval(refresh, 500);
    window.onload = refresh;
  </script>
</body>
</html>
)rawliteral";

String statusJson() {
  String body = "{\"led\":";
  body += ledState ? "true" : "false";
  body += ",\"status\":";
  body += statusFlag ? "true" : "false";
  body += "}";
  return body;
}

void sendResponse(WiFiClient &client, const char *status,
                  const char *contentType, const String &body) {
  client.print("HTTP/1.1 ");
  client.println(status);
  client.print("Content-Type: ");
  client.println(contentType);
  client.print("Content-Length: ");
  client.println(body.length());
  client.println("Connection: close");
  client.println();          // blank line ends the headers
  client.print(body);
}

void handleClient(WiFiClient &client) {
  client.setTimeout(HTTP_TIMEOUT_MS);

  // Parse the request line, e.g. "GET /status HTTP/1.1".
  String reqLine = client.readStringUntil('\n');
  reqLine.trim();
  if (reqLine.length() == 0) {
    client.stop();
    return;
  }

  int sp1 = reqLine.indexOf(' ');
  int sp2 = reqLine.indexOf(' ', sp1 + 1);
  String method = reqLine.substring(0, sp1);
  String path   = reqLine.substring(sp1 + 1, sp2);

  // Drain the remaining request headers (blank line terminates).
  while (client.connected()) {
    String h = client.readStringUntil('\n');
    if (h.length() <= 1) break;   // "\r" or empty marks the blank line
  }

  // Route.
  if (method == "GET" && path == "/") {
    sendResponse(client, "200 OK", "text/html", String(PAGE));
  } else if (method == "GET" && path == "/status") {
    sendResponse(client, "200 OK", "application/json", statusJson());
  } else if (method == "POST" && path == "/toggle") {
    ledState = !ledState;                         // command the output
    sendResponse(client, "200 OK", "application/json", statusJson());
  } else {
    sendResponse(client, "404 Not Found", "text/plain", String("Not found"));
  }

  client.flush();
  client.stop();
}

// ---------------------------------------------------------------------------
// Setup and loop
// ---------------------------------------------------------------------------

void setup() {
  Serial.begin(115200);

  pinMode(STATUS_LED, OUTPUT);
  pinMode(BTN_USER, INPUT);
  applyOutputs();   // start with the LED reflecting ledState (off)

  // Bring up the access point (known-good baseline pattern).
  WiFi.config(AP_IP);
  if (WiFi.beginAP(NETWORK_SSID, NETWORK_PASSWORD) != WL_AP_LISTENING) {
    Serial.println("Failed to start access point");
    while (true) { }   // halt: nothing else to do on the bench
  }

  server.begin();
  Serial.print("AP up. Join '");
  Serial.print(NETWORK_SSID);
  Serial.print("' then browse to http://");
  Serial.println(AP_IP);
}

void loop() {
  pollInputs();        // always responsive to the physical button
  applyOutputs();      // reflect ledState on the LED

  WiFiClient client = server.available();
  if (client) {
    handleClient(client);
  }
}
