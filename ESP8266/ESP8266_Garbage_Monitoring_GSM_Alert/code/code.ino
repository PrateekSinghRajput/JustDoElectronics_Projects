#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <TinyGPS++.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>

// ===================== USER CONFIGURATION =====================
const char* WIFI_SSID      = "Prateek";                  // Mobile hotspot SSID (2.4 GHz)
const char* WIFI_PASS      = "justdoelectronics@#12345"; // Mobile hotspot password
const String DEFAULT_PHONE = "+919975617490";            // Used only if NVS is empty

const double DEMO_LAT      = 18.629800; // Fallback latitude when GPS has no fix
const double DEMO_LON      = 73.799700; // Fallback longitude when GPS has no fix

// Sensor Polarity & Calibration Constants
const int   IR_ACTIVE_STATE = LOW;  // Standard FC-51 IR is LOW when blocked (change to HIGH if inverted)
const float BIN_HEIGHT_CM   = 30.0; // Total height from sensor to bottom of empty bin
const float FULL_OFFSET_CM  = 5.0;  // Distance from sensor when bin is 100% full
const int   GAS_THRESHOLD   = 3500; // 0-4095 ADC scale
// ==============================================================

// LCD, GPS, WebServer & NVS Objects
LiquidCrystal_I2C lcd(0x27, 16, 2); // Change 0x27 to 0x3F if screen stays blank
TinyGPSPlus gps;
WebServer server(80);
Preferences prefs;

// Sensor Pin Definitions
const int TRIG_PIN = 26;
const int ECHO_PIN = 25;
const int IR_PIN   = 14;
const int GAS_PIN  = 34; // ADC1 pin (safe to use with Wi-Fi)

// UART Pin Definitions
const int GSM_RX_PIN = 16; // ESP32 RX2 -> Connect to SIM800L TX
const int GSM_TX_PIN = 17; // ESP32 TX2 -> Connect to SIM800L RX
const int GPS_RX_PIN = 4;  // ESP32 Serial1 RX -> Connect to GPS TX
const int GPS_TX_PIN = 5;  // ESP32 Serial1 TX -> Connect to GPS RX

// Live System State
String phoneNumber        = DEFAULT_PHONE;
float  currentDistance    = BIN_HEIGHT_CM;
int    currentFillPercent = 0;
int    currentIrRaw       = HIGH;
bool   currentIrFull      = false;
bool   currentIsFull      = false;
int    currentGasValue    = 0;
bool   currentGasDetected = false;
String lastSmsStatus      = "Ready (Armed)";

// SIM800L GSM Signal & Registration State
bool   gsmOnline          = false;
bool   gsmRegistered      = false;
int    gsmCsq             = 99;
int    gsmDbm             = 0;
int    gsmSignalPct       = 0;
String gsmQuality         = "Checking...";
String gsmRegStatus       = "Checking...";

// IR Debounce, Anti-Spam Lock & Non-Blocking Timers
bool smsSentForFull            = false;
bool testSmsRequested          = false;
unsigned long irHoldStart      = 0;
unsigned long irClearStartTime = 0;
unsigned long lastSmsAttempt   = 0;
unsigned long lastSensorRead   = 0;
unsigned long lastGsmCheck     = 0;

const unsigned long IR_HOLD_MS         = 300;   // IR must stay blocked 0.3s to trigger SMS
const unsigned long RESET_DELAY_MS     = 3000;  // IR must stay clear 3s to re-arm SMS
const unsigned long SMS_RETRY_COOLDOWN = 15000; // Wait 15s before retrying a failed SMS
const unsigned long SENSOR_INTERVAL    = 400;   // Ultrasonic/Gas/LCD refresh interval
const unsigned long GSM_CHECK_INTERVAL = 10000; // Poll SIM800L signal every 10s

// ===================== MODERN GAUGE WEB GUI =====================
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>Smart Dustbin Monitor</title>
<style>
  :root {
    --bg: #060b16;
    --card: rgba(15, 23, 42, 0.88);
    --card-soft: rgba(30, 41, 59, 0.45);
    --border: rgba(148, 163, 184, 0.14);
    --text: #f8fafc;
    --muted: #94a3b8;
    --ok: #10b981;
    --warn: #f59e0b;
    --danger: #ef4444;
    --accent: #38bdf8;
    --btn: #2563eb;
  }
  * {
    box-sizing: border-box;
    margin: 0;
    padding: 0;
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Inter, sans-serif;
  }
  body {
    background:
      radial-gradient(circle at 12% 8%, rgba(56, 189, 248, 0.12), transparent 36%),
      radial-gradient(circle at 88% 12%, rgba(16, 185, 129, 0.10), transparent 34%),
      var(--bg);
    color: var(--text);
    min-height: 100vh;
    padding: 20px 16px 36px;
  }
  .wrap { max-width: 980px; margin: 0 auto; }

  /* Header */
  header {
    display: flex;
    justify-content: space-between;
    align-items: center;
    flex-wrap: wrap;
    gap: 12px;
    margin-bottom: 18px;
    padding: 16px 20px;
    background: var(--card);
    border: 1px solid var(--border);
    border-radius: 18px;
    backdrop-filter: blur(10px);
  }
  .brand { display: flex; align-items: center; gap: 12px; }
  .logo {
    width: 42px;
    height: 42px;
    border-radius: 12px;
    background: linear-gradient(135deg, #0ea5e9, #10b981);
    display: grid;
    place-items: center;
    box-shadow: 0 6px 20px rgba(14, 165, 233, 0.28);
    flex-shrink: 0;
  }
  .brand h1 { font-size: 1.2rem; font-weight: 700; letter-spacing: 0.2px; }
  .brand p { font-size: 0.78rem; color: var(--muted); margin-top: 2px; }
  .live-pill {
    display: inline-flex;
    align-items: center;
    gap: 8px;
    font-size: 0.8rem;
    font-weight: 600;
    color: #34d399;
    background: rgba(16, 185, 129, 0.12);
    padding: 7px 14px;
    border-radius: 999px;
    border: 1px solid rgba(16, 185, 129, 0.3);
  }
  .live-pill.offline {
    color: #f87171;
    background: rgba(239, 68, 68, 0.12);
    border-color: rgba(239, 68, 68, 0.35);
  }
  .dot {
    width: 8px;
    height: 8px;
    background: currentColor;
    border-radius: 50%;
    animation: pulse 1.6s infinite;
  }
  @keyframes pulse { 0%,100% { opacity: 1; transform: scale(1); } 50% { opacity: 0.35; transform: scale(0.85); } }

  /* Status Banner */
  .banner {
    padding: 13px 18px;
    border-radius: 14px;
    margin-bottom: 18px;
    font-size: 0.92rem;
    font-weight: 600;
    letter-spacing: 0.25px;
    display: flex;
    align-items: center;
    justify-content: center;
    gap: 10px;
    border: 1px solid var(--border);
    background: var(--card);
    transition: all 0.25s ease;
  }
  .banner.ok { border-color: rgba(16,185,129,0.4); color: #34d399; background: rgba(16,185,129,0.09); }
  .banner.warn { border-color: rgba(245,158,11,0.45); color: #fbbf24; background: rgba(245,158,11,0.11); }
  .banner.danger { border-color: rgba(239,68,68,0.55); color: #fca5a5; background: rgba(239,68,68,0.15); }

  /* Grids & Cards */
  .top-grid {
    display: grid;
    grid-template-columns: 1.2fr 1fr;
    gap: 16px;
    margin-bottom: 16px;
  }
  .mid-grid {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(260px, 1fr));
    gap: 16px;
    margin-bottom: 16px;
  }
  @media (max-width: 760px) {
    .top-grid { grid-template-columns: 1fr; }
  }
  .card {
    background: var(--card);
    border: 1px solid var(--border);
    border-radius: 18px;
    padding: 20px;
    backdrop-filter: blur(10px);
    box-shadow: 0 12px 30px rgba(0, 0, 0, 0.25);
  }
  .card-head {
    display: flex;
    justify-content: space-between;
    align-items: center;
    gap: 10px;
    margin-bottom: 12px;
  }
  .label {
    font-size: 0.76rem;
    text-transform: uppercase;
    letter-spacing: 0.9px;
    color: var(--muted);
    font-weight: 600;
  }
  .val {
    font-size: 2rem;
    font-weight: 700;
    font-variant-numeric: tabular-nums;
    line-height: 1.15;
  }
  .sub { font-size: 0.84rem; color: var(--muted); margin-top: 6px; }

  /* SVG Gauges */
  .gauge-wrap {
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    padding: 4px 0 6px;
  }
  .gauge-svg { width: 100%; max-width: 300px; height: auto; overflow: visible; }
  .gauge-svg.small { max-width: 245px; }
  .gauge-track { fill: none; stroke: #1e293b; stroke-width: 16; stroke-linecap: round; }
  .gauge-arc {
    fill: none;
    stroke: var(--ok);
    stroke-width: 16;
    stroke-linecap: round;
    transition: stroke-dashoffset 0.55s cubic-bezier(0.22, 1, 0.36, 1), stroke 0.35s ease;
  }
  .gauge-arc.small-arc { stroke-width: 14; }
  .gauge-track.small-track { stroke-width: 14; }
  .gauge-needle {
    transition: transform 0.55s cubic-bezier(0.22, 1, 0.36, 1);
  }
  .tick { stroke: #475569; stroke-width: 2; stroke-linecap: round; }
  .tick-label { fill: #64748b; font-size: 10px; font-weight: 600; text-anchor: middle; }
  .gauge-readout {
    text-align: center;
    margin-top: -12px;
  }
  .gauge-pct {
    font-size: 2.35rem;
    font-weight: 800;
    font-variant-numeric: tabular-nums;
    letter-spacing: -0.5px;
  }
  .gauge-unit { font-size: 1.1rem; color: var(--muted); font-weight: 600; margin-left: 2px; }

  /* Mini Stats Strip inside Gauge Card */
  .mini-stats {
    width: 100%;
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: 10px;
    margin-top: 14px;
  }
  .mini-box {
    background: var(--card-soft);
    border: 1px solid var(--border);
    border-radius: 12px;
    padding: 10px;
    text-align: center;
  }
  .mini-box .k { font-size: 0.7rem; text-transform: uppercase; letter-spacing: 0.6px; color: var(--muted); }
  .mini-box .v { font-size: 0.96rem; font-weight: 700; margin-top: 3px; font-variant-numeric: tabular-nums; }

  /* Signal Bars */
  .sig-row { display: flex; align-items: flex-end; justify-content: space-between; gap: 12px; margin-top: 4px; }
  .sig-bars { display: flex; align-items: flex-end; gap: 5px; height: 36px; padding-bottom: 4px; }
  .sig-bars span { width: 8px; background: #1e293b; border-radius: 3px; transition: background 0.3s ease; }
  .sig-bars span:nth-child(1) { height: 24%; }
  .sig-bars span:nth-child(2) { height: 42%; }
  .sig-bars span:nth-child(3) { height: 60%; }
  .sig-bars span:nth-child(4) { height: 80%; }
  .sig-bars span:nth-child(5) { height: 100%; }

  /* Badges */
  .badge {
    display: inline-flex;
    align-items: center;
    padding: 4px 11px;
    border-radius: 999px;
    font-size: 0.74rem;
    font-weight: 700;
    letter-spacing: 0.4px;
  }
  .b-ok { background: rgba(16,185,129,0.16); color: #34d399; border: 1px solid rgba(16,185,129,0.28); }
  .b-warn { background: rgba(245,158,11,0.16); color: #fbbf24; border: 1px solid rgba(245,158,11,0.3); }
  .b-danger { background: rgba(239,68,68,0.18); color: #f87171; border: 1px solid rgba(239,68,68,0.35); }

  /* GPS & Form Controls */
  .gps-row {
    display: flex;
    justify-content: space-between;
    align-items: center;
    flex-wrap: wrap;
    gap: 12px;
  }
  .coords { font-size: 1.15rem; font-weight: 700; font-variant-numeric: tabular-nums; letter-spacing: 0.3px; }
  .row { display: flex; gap: 10px; flex-wrap: wrap; margin-top: 14px; }
  input[type="tel"] {
    flex: 1;
    min-width: 200px;
    background: #060b16;
    border: 1px solid #334155;
    color: var(--text);
    padding: 12px 14px;
    border-radius: 12px;
    font-size: 0.95rem;
    outline: none;
    transition: border-color 0.2s;
  }
  input[type="tel"]:focus { border-color: var(--accent); }
  button, .btn-link {
    background: linear-gradient(135deg, #2563eb, #0ea5e9);
    color: #fff;
    border: none;
    padding: 12px 18px;
    border-radius: 12px;
    font-size: 0.88rem;
    font-weight: 600;
    cursor: pointer;
    text-decoration: none;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    gap: 8px;
    transition: transform 0.15s ease, filter 0.2s ease;
  }
  button:hover, .btn-link:hover { filter: brightness(1.12); transform: translateY(-1px); }
  .btn-secondary {
    background: #1e293b;
    border: 1px solid #334155;
    color: var(--text);
  }
  .toast { margin-top: 10px; font-size: 0.84rem; min-height: 20px; font-weight: 500; }
</style>
</head>
<body>
<div class="wrap">
  <header>
    <div class="brand">
      <div class="logo">
        <svg width="22" height="22" viewBox="0 0 24 24" fill="none" stroke="#fff" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">
          <polyline points="3 6 5 6 21 6"></polyline>
          <path d="M19 6l-1 14a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2L5 6"></path>
          <path d="M10 11v6"></path>
          <path d="M14 11v6"></path>
          <path d="M9 6V4a1 1 0 0 1 1-1h4a1 1 0 0 1 1 1v2"></path>
        </svg>
      </div>
      <div>
        <h1>Smart Dustbin Monitor</h1>
        <p>ESP32 Live Telemetry &amp; GSM/GPS Alert Console</p>
      </div>
    </div>
    <div id="livePill" class="live-pill"><span class="dot"></span><span id="conn">Live</span></div>
  </header>

  <div id="statusBanner" class="banner ok">Connecting to ESP32 sensors...</div>

  <!-- Top Row: Ultrasonic Fill Gauge + Gas Arc Gauge -->
  <div class="top-grid">
    <div class="card">
      <div class="card-head">
        <span class="label">Ultrasonic Fill Level Gauge</span>
        <span id="fillBadge" class="badge b-ok">READY</span>
      </div>
      <div class="gauge-wrap">
        <svg class="gauge-svg" viewBox="0 0 260 155" aria-label="Ultrasonic Fill Level Gauge">
          <defs>
            <filter id="glow" x="-20%" y="-20%" width="140%" height="140%">
              <feGaussianBlur stdDeviation="3.5" result="blur" />
              <feMerge>
                <feMergeNode in="blur" />
                <feMergeNode in="SourceGraphic" />
              </feMerge>
            </filter>
          </defs>
          <!-- Major & Minor Ticks around (130, 132) -->
          <line class="tick" x1="130" y1="22" x2="130" y2="30" transform="rotate(-90 130 132)" />
          <line class="tick" x1="130" y1="22" x2="130" y2="30" transform="rotate(-45 130 132)" />
          <line class="tick" x1="130" y1="22" x2="130" y2="30" transform="rotate(0 130 132)" />
          <line class="tick" x1="130" y1="22" x2="130" y2="30" transform="rotate(45 130 132)" />
          <line class="tick" x1="130" y1="22" x2="130" y2="30" transform="rotate(90 130 132)" />

          <!-- Tick Labels -->
          <text class="tick-label" x="14" y="136">0%</text>
          <text class="tick-label" x="44" y="54">25%</text>
          <text class="tick-label" x="130" y="15">50%</text>
          <text class="tick-label" x="216" y="54">75%</text>
          <text class="tick-label" x="246" y="136">100%</text>

          <!-- Background Track & Animated Fill Arc (r=92, len=289.03) -->
          <path class="gauge-track" d="M 38 132 A 92 92 0 0 1 222 132" />
          <path id="fillArc" class="gauge-arc" d="M 38 132 A 92 92 0 0 1 222 132"
                stroke-dasharray="289.03" stroke-dashoffset="289.03" filter="url(#glow)" />

          <!-- Animated Needle -->
          <g id="fillNeedle" class="gauge-needle" style="transform-origin: 130px 132px; transform: rotate(-90deg);">
            <polygon points="126.5,132 133.5,132 130,54" fill="#f8fafc" opacity="0.92" />
          </g>
          <circle cx="130" cy="132" r="9" fill="#0f172a" stroke="#f8fafc" stroke-width="3" />
        </svg>

        <div class="gauge-readout">
          <div class="gauge-pct"><span id="fillPct">--</span><span class="gauge-unit">%</span></div>
        </div>

        <div class="mini-stats">
          <div class="mini-box">
            <div class="k">Distance</div>
            <div class="v"><span id="dist">--</span> cm</div>
          </div>
          <div class="mini-box">
            <div class="k">Bin Depth</div>
            <div class="v"><span id="binDepth">30</span> cm</div>
          </div>
          <div class="mini-box">
            <div class="k">Free Space</div>
            <div class="v"><span id="freePct">--</span>%</div>
          </div>
        </div>
      </div>
    </div>

    <!-- Gas Sensor Gauge Card -->
    <div class="card">
      <div class="card-head">
        <span class="label">Air Quality / Gas Gauge</span>
        <span id="gasBadge" class="badge b-ok">NORMAL</span>
      </div>
      <div class="gauge-wrap">
        <svg class="gauge-svg small" viewBox="0 0 220 132" aria-label="Gas Sensor Gauge">
          <!-- Track & Arc (center 110,112, r=78, len=245.04) -->
          <path class="gauge-track small-track" d="M 32 112 A 78 78 0 0 1 188 112" />
          <path id="gasArc" class="gauge-arc small-arc" d="M 32 112 A 78 78 0 0 1 188 112"
                stroke-dasharray="245.04" stroke-dashoffset="245.04" />
          <!-- Threshold Marker -->
          <line id="gasThreshMark" x1="110" y1="22" x2="110" y2="44" stroke="#ef4444" stroke-width="3" stroke-linecap="round"
                style="transform-origin: 110px 112px; transform: rotate(64deg);" />
          <text class="tick-label" x="18" y="116">0</text>
          <text class="tick-label" x="110" y="18">2048</text>
          <text class="tick-label" x="202" y="116">4095</text>
        </svg>

        <div class="gauge-readout">
          <div class="gauge-pct" style="font-size:2rem;"><span id="gasVal">--</span><span class="gauge-unit">ADC</span></div>
        </div>

        <div class="mini-stats" style="grid-template-columns: repeat(2, 1fr);">
          <div class="mini-box">
            <div class="k">Alert Threshold</div>
            <div class="v" id="gasThresh">--</div>
          </div>
          <div class="mini-box">
            <div class="k">Gas Load</div>
            <div class="v"><span id="gasPct">--</span>%</div>
          </div>
        </div>
      </div>
    </div>
  </div>

  <!-- Middle Row: IR Full Sensor + SIM800L GSM Signal + GPS Location -->
  <div class="mid-grid">
    <div class="card">
      <div class="card-head">
        <span class="label">IR Full Sensor (GPIO 27)</span>
        <span id="irBadge" class="badge b-ok">CLEAR</span>
      </div>
      <div class="val" id="irState">--</div>
      <div class="sub">Pin Level: <strong id="irRaw" style="color:#f8fafc;">--</strong></div>
      <div class="sub">SMS Trigger Lock: <strong id="smsLock" style="color:#f8fafc;">--</strong></div>
    </div>

    <div class="card">
      <div class="card-head">
        <span class="label">SIM800L GSM Signal</span>
        <span id="gsmBadge" class="badge b-warn">CHECKING</span>
      </div>
      <div class="sig-row">
        <div class="val" id="gsmPct">--</div>
        <div class="sig-bars" id="sigBars">
          <span></span><span></span><span></span><span></span><span></span>
        </div>
      </div>
      <div class="sub" id="gsmDetail">Checking module...</div>
      <div class="sub">Network: <strong id="gsmReg" style="color:#f8fafc;">--</strong></div>
    </div>

    <div class="card">
      <div class="card-head">
        <span class="label">GPS Location</span>
        <span id="gpsBadge" class="badge b-warn">FALLBACK</span>
      </div>
      <div class="coords" id="coords">-- , --</div>
      <div class="sub" id="gpsSource">Waiting for fix...</div>
      <div style="margin-top: 14px;">
        <a id="mapLink" class="btn-link" href="#" target="_blank" style="width:100%;">Open in Google Maps</a>
      </div>
    </div>
  </div>

  <!-- Bottom Card: SMS Recipient & NVS Settings -->
  <div class="card">
    <div class="card-head" style="margin-bottom: 6px;">
      <span class="label">GSM SMS Alert Settings (Saved in ESP32 NVS Flash)</span>
      <span id="smsStatusBadge" class="badge b-ok">READY</span>
    </div>
    <div class="sub">Active Recipient: <strong id="savedPhone" style="color:#f8fafc;">--</strong></div>
    <form id="phoneForm" class="row">
      <input type="tel" id="phoneInput" placeholder="+919975617490" required>
      <button type="submit">Save Number</button>
      <button type="button" id="testBtn" class="btn-secondary">Send Test SMS</button>
    </form>
    <div id="toast" class="toast"></div>
  </div>
</div>

<script>
const FILL_ARC_LEN = 289.03;
const GAS_ARC_LEN  = 245.04;
let phoneInitialized = false;

async function fetchStatus() {
  try {
    const res = await fetch('/api/status');
    const d = await res.json();

    // Connection pill
    const pill = document.getElementById('livePill');
    pill.classList.remove('offline');
    document.getElementById('conn').textContent = 'Live';

    // 1. Ultrasonic Gauge Update
    const fill = Math.max(0, Math.min(100, d.fill));
    const fillOffset = FILL_ARC_LEN * (1 - fill / 100);
    const fillAngle = -90 + (fill / 100) * 180;
    const fillColor = fill >= 90 ? '#ef4444' : (fill >= 50 ? '#f59e0b' : '#10b981');

    const fillArc = document.getElementById('fillArc');
    fillArc.style.strokeDashoffset = fillOffset.toFixed(2);
    fillArc.style.stroke = fillColor;
    document.getElementById('fillNeedle').style.transform = 'rotate(' + fillAngle.toFixed(1) + 'deg)';

    document.getElementById('fillPct').textContent = fill;
    document.getElementById('fillPct').style.color = fillColor;
    document.getElementById('dist').textContent = d.distance.toFixed(1);
    document.getElementById('binDepth').textContent = d.binHeight.toFixed(0);
    document.getElementById('freePct').textContent = (100 - fill);

    const fillB = document.getElementById('fillBadge');
    if (d.isFull) {
      fillB.textContent = 'FULL';
      fillB.className = 'badge b-danger';
    } else if (fill >= 50) {
      fillB.textContent = 'HALF FULL';
      fillB.className = 'badge b-warn';
    } else {
      fillB.textContent = 'NORMAL';
      fillB.className = 'badge b-ok';
    }

    // 2. Gas Arc Gauge Update
    const gasRatio = Math.max(0, Math.min(1, d.gas / 4095));
    const gasPct = Math.round(gasRatio * 100);
    const gasOffset = GAS_ARC_LEN * (1 - gasRatio);
    const gasColor = d.gasAlert ? '#ef4444' : (d.gas >= d.gasThreshold * 0.75 ? '#f59e0b' : '#38bdf8');

    const gasArc = document.getElementById('gasArc');
    gasArc.style.strokeDashoffset = gasOffset.toFixed(2);
    gasArc.style.stroke = gasColor;

    const threshAngle = -90 + Math.max(0, Math.min(1, d.gasThreshold / 4095)) * 180;
    document.getElementById('gasThreshMark').style.transform = 'rotate(' + threshAngle.toFixed(1) + 'deg)';

    document.getElementById('gasVal').textContent = d.gas;
    document.getElementById('gasVal').style.color = gasColor;
    document.getElementById('gasThresh').textContent = d.gasThreshold;
    document.getElementById('gasPct').textContent = gasPct;

    const gasB = document.getElementById('gasBadge');
    gasB.textContent = d.gasAlert ? 'BAD GAS ALERT' : 'AIR NORMAL';
    gasB.className = 'badge ' + (d.gasAlert ? 'b-danger' : 'b-ok');

    // 3. IR Full Sensor Card
    document.getElementById('irState').textContent = d.irFull ? 'BLOCKED' : 'CLEAR';
    document.getElementById('irState').style.color = d.irFull ? '#f87171' : '#34d399';
    document.getElementById('irRaw').textContent = d.irRaw === 0 ? 'LOW (0)' : 'HIGH (1)';
    document.getElementById('smsLock').textContent = d.smsLocked ? 'SENT (Locked)' : 'ARMED';
    const irB = document.getElementById('irBadge');
    irB.textContent = d.irFull ? 'DUSTBIN FULL' : 'CLEAR';
    irB.className = 'badge ' + (d.irFull ? 'b-danger' : 'b-ok');

    // 4. SIM800L GSM Signal Card
    const gsmValid = d.gsmOnline && d.gsmCsq !== 99 && d.gsmPct > 0;
    document.getElementById('gsmPct').textContent = gsmValid ? (d.gsmPct + '%') : (d.gsmOnline ? '0%' : 'OFF');
    if (!d.gsmOnline) {
      document.getElementById('gsmDetail').textContent = 'No response (check power/wiring)';
    } else if (d.gsmCsq === 99) {
      document.getElementById('gsmDetail').textContent = 'CSQ: 99 (Searching...)';
    } else {
      document.getElementById('gsmDetail').textContent = d.gsmDbm + ' dBm (CSQ ' + d.gsmCsq + '/31)';
    }
    document.getElementById('gsmReg').textContent = d.gsmRegStatus;

    const activeBars = gsmValid ? Math.max(1, Math.min(5, Math.ceil(d.gsmPct / 20))) : 0;
    const barColor = d.gsmPct >= 50 ? '#10b981' : (d.gsmPct >= 25 ? '#f59e0b' : '#ef4444');
    document.querySelectorAll('#sigBars span').forEach((el, idx) => {
      el.style.background = idx < activeBars ? barColor : '#1e293b';
    });

    const gsmB = document.getElementById('gsmBadge');
    gsmB.textContent = d.gsmRegistered ? d.gsmQuality.toUpperCase() : d.gsmRegStatus.toUpperCase();
    if (d.gsmRegistered && (d.gsmQuality === 'Excellent' || d.gsmQuality === 'Good')) {
      gsmB.className = 'badge b-ok';
    } else if (d.gsmRegistered) {
      gsmB.className = 'badge b-warn';
    } else {
      gsmB.className = 'badge b-danger';
    }

    // 5. GPS Location Card
    document.getElementById('coords').textContent = d.lat.toFixed(6) + ', ' + d.lon.toFixed(6);
    document.getElementById('gpsSource').textContent = d.gpsFix ? 'Active Satellite Fix' : 'Fallback Coordinates (No Signal)';
    const gpsB = document.getElementById('gpsBadge');
    gpsB.textContent = d.gpsFix ? 'LIVE FIX' : 'FALLBACK';
    gpsB.className = 'badge ' + (d.gpsFix ? 'b-ok' : 'b-warn');
    document.getElementById('mapLink').href = 'https://maps.google.com/?q=' + d.lat.toFixed(6) + ',' + d.lon.toFixed(6);

    // 6. SMS Settings Card
    document.getElementById('savedPhone').textContent = d.phone;
    const smsBadge = document.getElementById('smsStatusBadge');
    smsBadge.textContent = d.smsStatus.toUpperCase();
    if (d.smsStatus.indexOf('Failed') !== -1) {
      smsBadge.className = 'badge b-danger';
    } else if (d.smsStatus.indexOf('Sending') !== -1) {
      smsBadge.className = 'badge b-warn';
    } else {
      smsBadge.className = 'badge b-ok';
    }
    if (!phoneInitialized) {
      document.getElementById('phoneInput').value = d.phone;
      phoneInitialized = true;
    }

    // 7. Top Alert Banner
    const banner = document.getElementById('statusBanner');
    if (d.isFull && d.gasAlert) {
      banner.textContent = 'CRITICAL ALERT: DUSTBIN FULL & HAZARDOUS GAS DETECTED';
      banner.className = 'banner danger';
    } else if (d.gasAlert) {
      banner.textContent = 'ALERT: HAZARDOUS GAS / ODOR DETECTED';
      banner.className = 'banner danger';
    } else if (d.isFull) {
      banner.textContent = 'ALERT: DUSTBIN IS FULL - COLLECTION NEEDED';
      banner.className = 'banner danger';
    } else if (fill >= 50) {
      banner.textContent = 'STATUS: DUSTBIN HALF FULL';
      banner.className = 'banner warn';
    } else {
      banner.textContent = 'STATUS: SYSTEM NORMAL - READY FOR USE';
      banner.className = 'banner ok';
    }
  } catch (e) {
    const pill = document.getElementById('livePill');
    pill.classList.add('offline');
    document.getElementById('conn').textContent = 'Reconnecting...';
  }
}

document.getElementById('phoneForm').addEventListener('submit', async (e) => {
  e.preventDefault();
  const phone = document.getElementById('phoneInput').value.trim();
  const toast = document.getElementById('toast');
  try {
    const body = new URLSearchParams({ phone });
    const res = await fetch('/api/phone', { method: 'POST', body });
    const d = await res.json();
    if (d.ok) {
      toast.style.color = '#34d399';
      toast.textContent = 'Saved permanently to ESP32 memory: ' + d.phone;
      document.getElementById('savedPhone').textContent = d.phone;
    } else {
      toast.style.color = '#f87171';
      toast.textContent = d.error || 'Invalid phone number';
    }
  } catch (err) {
    toast.style.color = '#f87171';
    toast.textContent = 'Failed to communicate with ESP32';
  }
});

document.getElementById('testBtn').addEventListener('click', async () => {
  const toast = document.getElementById('toast');
  toast.style.color = '#fbbf24';
  toast.textContent = 'Sending Test SMS via SIM800L (wait up to 12s)...';
  try {
    const res = await fetch('/api/test-sms', { method: 'POST' });
    const d = await res.json();
    toast.style.color = '#34d399';
    toast.textContent = d.message;
  } catch (err) {
    toast.style.color = '#f87171';
    toast.textContent = 'Failed to request Test SMS';
  }
});

fetchStatus();
setInterval(fetchStatus, 1000);
</script>
</body>
</html>
)rawliteral";

// ===================== HELPER FUNCTIONS =====================

void feedGPS(unsigned long ms) {
  unsigned long start = millis();
  while (millis() - start < ms) {
    while (Serial1.available() > 0) {
      gps.encode(Serial1.read());
    }
    server.handleClient();
  }
}

String sendATAndRead(const String &cmd, unsigned long waitMs = 1000, bool logToSerial = false) {
  while (Serial2.available()) {
    Serial2.read();
  }
  Serial2.print(cmd);
  Serial2.print("\r");

  String response = "";
  unsigned long start = millis();
  while (millis() - start < waitMs) {
    while (Serial2.available()) {
      char c = (char)Serial2.read();
      response += c;
      if (logToSerial) Serial.write(c);
    }
    while (Serial1.available()) {
      gps.encode(Serial1.read());
    }
    server.handleClient();

    if (response.indexOf("OK") != -1 || response.indexOf("ERROR") != -1) {
      break;
    }
  }
  return response;
}

void updateGsmStatus() {
  String csqResp = sendATAndRead("AT+CSQ", 600);
  int idx = csqResp.indexOf("+CSQ:");
  if (idx != -1) {
    gsmOnline = true;
    int commaIdx = csqResp.indexOf(',', idx);
    if (commaIdx != -1) {
      String rssiStr = csqResp.substring(idx + 5, commaIdx);
      rssiStr.trim();

      if (rssiStr.length() > 0 && isDigit(rssiStr.charAt(0))) {
        int rssi = rssiStr.toInt();
        if (rssi == 99 || rssi > 31) {
          gsmCsq       = 99;
          gsmDbm       = 0;
          gsmSignalPct = 0;
          gsmQuality   = "No Signal";
        } else {
          gsmCsq       = rssi;
          gsmDbm       = -113 + (rssi * 2);
          gsmSignalPct = constrain(map(rssi, 0, 31, 0, 100), 0, 100);

          if (rssi >= 20)      gsmQuality = "Excellent";
          else if (rssi >= 15) gsmQuality = "Good";
          else if (rssi >= 10) gsmQuality = "OK";
          else if (rssi >= 2)  gsmQuality = "Marginal";
          else                 gsmQuality = "No Signal";
        }
      }
    }
  } else {
    gsmOnline     = false;
    gsmRegistered = false;
    gsmCsq        = 99;
    gsmDbm        = 0;
    gsmSignalPct  = 0;
    gsmQuality    = "Module Offline";
    gsmRegStatus  = "Offline";
    return;
  }

  String regResp = sendATAndRead("AT+CREG?", 600);
  int regIdx = regResp.indexOf("+CREG:");
  if (regIdx != -1) {
    int comma = regResp.indexOf(',', regIdx);
    if (comma != -1 && comma + 1 < (int)regResp.length()) {
      char stat = regResp.charAt(comma + 1);
      if (stat == '1') {
        gsmRegistered = true;
        gsmRegStatus  = "Registered (Home)";
      } else if (stat == '5') {
        gsmRegistered = true;
        gsmRegStatus  = "Registered (Roaming)";
      } else if (stat == '2') {
        gsmRegistered = false;
        gsmRegStatus  = "Searching Network";
      } else if (stat == '3') {
        gsmRegistered = false;
        gsmRegStatus  = "Reg Denied";
      } else {
        gsmRegistered = false;
        gsmRegStatus  = "Not Registered";
      }
    }
  }
}

bool hasValidGpsFix() {
  return gps.location.isValid() &&
         (gps.location.age() < 10000) &&
         (gps.location.lat() != 0.0 || gps.location.lng() != 0.0);
}

bool sendDustbinFullSMS(int fillPercent, int gasValue, bool gasDetected, bool isTest = false) {
  bool gpsFix = hasValidGpsFix();
  double lat = gpsFix ? gps.location.lat() : DEMO_LAT;
  double lon = gpsFix ? gps.location.lng() : DEMO_LON;

  String message = isTest ? "TEST: Smart Dustbin Online\n"
                          : "Smart Dustbin is FULL\n";
  message += "Level:" + String(fillPercent) + "% Gas:" + String(gasValue);
  message += gasDetected ? " (BAD)\n" : " (OK)\n";
  message += gpsFix ? "GPS: " : "Location: ";
  message += "https://maps.google.com/?q=" + String(lat, 6) + "," + String(lon, 6);

  Serial.println("\n================ SMS TX START ================");
  Serial.println(isTest ? "Trigger: WEB TEST BUTTON" : "Trigger: IR SENSOR FULL");
  Serial.println("To: " + phoneNumber);
  Serial.println(message);

  lastSmsStatus = isTest ? "Sending Test SMS..." : "Sending IR Full SMS...";
  lcd.setCursor(0, 1);
  lcd.print("Sending SMS...  ");

  String modeResp = sendATAndRead("AT+CMGF=1", 1000, true);
  if (modeResp.indexOf("OK") == -1) {
    Serial.println("\n[ERR] SIM800L did not accept AT+CMGF=1");
    lastSmsStatus = "Failed: Modem Busy";
    lcd.setCursor(0, 1);
    lcd.print("GSM Mode Error! ");
    feedGPS(1200);
    return false;
  }
  sendATAndRead("AT+CSCS=\"GSM\"", 600, false);

  while (Serial2.available()) Serial2.read();

  Serial2.print("AT+CMGS=\"");
  Serial2.print(phoneNumber);
  Serial2.print("\"\r");

  // Wait up to 3s for '>' prompt
  String promptResp = "";
  unsigned long t0 = millis();
  bool gotPrompt = false;
  while (millis() - t0 < 3000) {
    while (Serial2.available()) {
      char c = (char)Serial2.read();
      Serial.write(c);
      promptResp += c;
      if (c == '>') {
        gotPrompt = true;
        break;
      }
    }
    if (gotPrompt || promptResp.indexOf("ERROR") != -1) break;
    server.handleClient();
  }

  if (!gotPrompt) {
    Serial2.write(27); // ESC to cancel pending SMS
    Serial.println("\n[ERR] No '>' prompt. Resp: " + promptResp);
    lastSmsStatus = "Failed: No Prompt";
    lcd.setCursor(0, 1);
    lcd.print("SMS Prompt Fail!");
    feedGPS(1200);
    return false;
  }

  Serial2.print(message);
  delay(200);
  Serial2.write(26); // Ctrl+Z

  // Wait up to 12s for +CMGS: confirmation
  String smsResp = "";
  unsigned long waitStart = millis();
  while (millis() - waitStart < 12000) {
    while (Serial2.available()) {
      char c = (char)Serial2.read();
      Serial.write(c);
      smsResp += c;
    }
    while (Serial1.available()) {
      gps.encode(Serial1.read());
    }
    server.handleClient();

    if (smsResp.indexOf("+CMGS:") != -1 ||
        smsResp.indexOf("ERROR") != -1 ||
        smsResp.indexOf("UNDER-VOLTAGE") != -1 ||
        smsResp.indexOf("RDY") != -1) {
      break;
    }
  }
  Serial.println("\n================= SMS TX END =================");

  if (smsResp.indexOf("+CMGS:") != -1) {
    lastSmsStatus = isTest ? "Test SMS Sent (OK)" : "IR Full SMS Sent (OK)";
    lcd.setCursor(0, 1);
    lcd.print("SMS Alert Sent! ");
    feedGPS(1500);
    return true;
  } else if (smsResp.indexOf("UNDER-VOLTAGE") != -1 || smsResp.indexOf("RDY") != -1) {
    lastSmsStatus = "Failed: Power Drop";
    lcd.setCursor(0, 1);
    lcd.print("GSM Power Drop! ");
  } else if (smsResp.indexOf("ERROR") != -1) {
    lastSmsStatus = "Failed: SIM/Carrier Err";
    lcd.setCursor(0, 1);
    lcd.print("SMS Carrier Err!");
  } else {
    lastSmsStatus = "Failed: Timeout";
    lcd.setCursor(0, 1);
    lcd.print("SMS Timeout!    ");
  }
  feedGPS(1500);
  return false;
}

float getDistanceCM() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  long duration = pulseIn(ECHO_PIN, HIGH, 30000);
  if (duration == 0) {
    return BIN_HEIGHT_CM;
  }
  return (duration * 0.0343) / 2.0;
}

String sanitizePhone(String input) {
  input.trim();
  String clean = "";
  for (unsigned int i = 0; i < input.length(); i++) {
    char c = input.charAt(i);
    if ((c >= '0' && c <= '9') || (c == '+' && clean.length() == 0)) {
      clean += c;
    }
  }
  return clean;
}

// ===================== WEB ROUTES =====================

void handleRoot() {
  server.send_P(200, "text/html", INDEX_HTML);
}

void handleApiStatus() {
  bool gpsFix = hasValidGpsFix();
  double lat = gpsFix ? gps.location.lat() : DEMO_LAT;
  double lon = gpsFix ? gps.location.lng() : DEMO_LON;

  String json = "{";
  json += "\"distance\":" + String(currentDistance, 1) + ",";
  json += "\"binHeight\":" + String(BIN_HEIGHT_CM, 1) + ",";
  json += "\"fill\":" + String(currentFillPercent) + ",";
  json += "\"irRaw\":" + String(currentIrRaw) + ",";
  json += "\"irFull\":" + String(currentIrFull ? "true" : "false") + ",";
  json += "\"smsLocked\":" + String(smsSentForFull ? "true" : "false") + ",";
  json += "\"isFull\":" + String(currentIsFull ? "true" : "false") + ",";
  json += "\"gas\":" + String(currentGasValue) + ",";
  json += "\"gasThreshold\":" + String(GAS_THRESHOLD) + ",";
  json += "\"gasAlert\":" + String(currentGasDetected ? "true" : "false") + ",";
  json += "\"gsmOnline\":" + String(gsmOnline ? "true" : "false") + ",";
  json += "\"gsmRegistered\":" + String(gsmRegistered ? "true" : "false") + ",";
  json += "\"gsmRegStatus\":\"" + gsmRegStatus + "\",";
  json += "\"gsmCsq\":" + String(gsmCsq) + ",";
  json += "\"gsmDbm\":" + String(gsmDbm) + ",";
  json += "\"gsmPct\":" + String(gsmSignalPct) + ",";
  json += "\"gsmQuality\":\"" + gsmQuality + "\",";
  json += "\"gpsFix\":" + String(gpsFix ? "true" : "false") + ",";
  json += "\"lat\":" + String(lat, 6) + ",";
  json += "\"lon\":" + String(lon, 6) + ",";
  json += "\"phone\":\"" + phoneNumber + "\",";
  json += "\"smsStatus\":\"" + lastSmsStatus + "\"";
  json += "}";

  server.send(200, "application/json", json);
}

void handleSavePhone() {
  if (!server.hasArg("phone")) {
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"Missing phone parameter\"}");
    return;
  }

  String clean = sanitizePhone(server.arg("phone"));
  if (clean.length() < 10 || clean.length() > 16) {
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"Enter 10-15 digits (e.g. +919975617490)\"}");
    return;
  }

  prefs.putString("phone", clean);
  phoneNumber = clean;
  Serial.println("Updated & saved SMS number to NVS: " + phoneNumber);

  server.send(200, "application/json", "{\"ok\":true,\"phone\":\"" + phoneNumber + "\"}");
}

void handleTestSms() {
  testSmsRequested = true;
  server.send(200, "application/json", "{\"ok\":true,\"message\":\"Queued Test SMS to " + phoneNumber + "...\"}");
}

// ===================== SETUP & LOOP =====================

void setup() {
  Serial.begin(115200);

  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  pinMode(IR_PIN, INPUT_PULLUP);
  pinMode(GAS_PIN, INPUT);

  prefs.begin("dustbin", false);
  phoneNumber = prefs.getString("phone", DEFAULT_PHONE);
  Serial.println("Loaded SMS Number from NVS: " + phoneNumber);

  Serial1.begin(9600, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
  Serial2.begin(9600, SERIAL_8N1, GSM_RX_PIN, GSM_TX_PIN);

  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print(" Smart Dustbin  ");
  lcd.setCursor(0, 1);
  lcd.print("Connecting WiFi ");

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 30) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    String ip = WiFi.localIP().toString();
    Serial.println("WiFi Connected! Open browser at: http://" + ip);
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("IP Address:     ");
    lcd.setCursor(0, 1);
    lcd.print(ip);
    delay(5000);
  } else {
    Serial.println("WiFi Failed - continuing in Offline Mode");
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("WiFi Not Found! ");
    lcd.setCursor(0, 1);
    lcd.print("Offline Mode... ");
    delay(2500);
  }

  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/status", HTTP_GET, handleApiStatus);
  server.on("/api/phone", HTTP_POST, handleSavePhone);
  server.on("/api/test-sms", HTTP_POST, handleTestSms);
  server.begin();

  // Initialize SIM800L
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(" Init SIM800L...");
  lcd.setCursor(0, 1);
  lcd.print(WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "No WiFi");
  feedGPS(3000);

  sendATAndRead("AT", 800, true);
  sendATAndRead("ATE0", 500, false);
  sendATAndRead("AT+CMEE=2", 600, true);
  sendATAndRead("AT+CMGF=1", 800, true);
  sendATAndRead("AT+CSCS=\"GSM\"", 600, false);

  updateGsmStatus();
  lastGsmCheck = millis();

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("GSM: " + gsmQuality);
  lcd.setCursor(0, 1);
  if (gsmRegistered) {
    lcd.print("CSQ:" + String(gsmCsq) + " " + String(gsmDbm) + "dBm");
  } else {
    lcd.print(gsmRegStatus.substring(0, 16));
  }
  feedGPS(2000);
  lcd.clear();
}

void loop() {
  // 1. Continuously service webpage and GPS UART
  server.handleClient();
  while (Serial1.available() > 0) {
    gps.encode(Serial1.read());
  }

  // 2. Continuously monitor IR sensor with 300ms stability debounce
  currentIrRaw = digitalRead(IR_PIN);
  bool irTriggeredNow = (currentIrRaw == IR_ACTIVE_STATE);

  if (irTriggeredNow) {
    irClearStartTime = 0;
    if (irHoldStart == 0) {
      irHoldStart = millis();
    }
    if (millis() - irHoldStart >= IR_HOLD_MS) {
      currentIrFull = true;
      currentFillPercent = 100;
      currentIsFull = true;

      bool retryAllowed = (lastSmsAttempt == 0) || (millis() - lastSmsAttempt >= SMS_RETRY_COOLDOWN);
      if (!smsSentForFull && retryAllowed) {
        lastSmsAttempt = millis();
        bool sentOk = sendDustbinFullSMS(100, currentGasValue, currentGasDetected, false);
        if (sentOk) {
          smsSentForFull = true;
        }
      }
    }
  } else {
    irHoldStart = 0;
    currentIrFull = false;

    if (smsSentForFull) {
      if (irClearStartTime == 0) {
        irClearStartTime = millis();
      } else if (millis() - irClearStartTime >= RESET_DELAY_MS) {
        smsSentForFull = false;
        lastSmsAttempt = 0;
        irClearStartTime = 0;
        lastSmsStatus = "Ready (Armed)";
        Serial.println("[IR] Bin cleared for 3s -> SMS alert re-armed.");
      }
    }
  }

  // 3. Handle manual Test SMS button from webpage
  if (testSmsRequested) {
    testSmsRequested = false;
    sendDustbinFullSMS(currentFillPercent, currentGasValue, currentGasDetected, true);
  }

  // 4. Poll SIM800L signal every 10 seconds
  if (millis() - lastGsmCheck >= GSM_CHECK_INTERVAL) {
    lastGsmCheck = millis();
    updateGsmStatus();
  }

  // 5. Read Ultrasonic & Gas sensors and refresh LCD every 400ms
  if (millis() - lastSensorRead >= SENSOR_INTERVAL) {
    lastSensorRead = millis();

    currentDistance = getDistanceCM();
    int ultraPercent = map((long)currentDistance, (long)BIN_HEIGHT_CM, (long)FULL_OFFSET_CM, 0, 100);
    ultraPercent = constrain(ultraPercent, 0, 100);

    currentFillPercent = currentIrFull ? 100 : ultraPercent;
    currentIsFull = (currentIrFull || currentFillPercent >= 90);

    currentGasValue = analogRead(GAS_PIN);
    currentGasDetected = (currentGasValue >= GAS_THRESHOLD);

    Serial.print("Fill: ");
    Serial.print(currentFillPercent);
    Serial.print("% | IR_RAW: ");
    Serial.print(currentIrRaw);
    Serial.print(" (");
    Serial.print(currentIrFull ? "FULL" : "CLEAR");
    Serial.print(") | Lock: ");
    Serial.print(smsSentForFull ? "SENT" : "ARMED");
    Serial.print(" | Gas: ");
    Serial.print(currentGasValue);
    Serial.print(" | GSM CSQ: ");
    Serial.println(gsmCsq);

    lcd.setCursor(0, 0);
    lcd.print("L:");
    lcd.print(currentFillPercent);
    lcd.print("% ");
    lcd.print("Gas:");
    lcd.print(currentGasValue);
    lcd.print("    ");

    lcd.setCursor(0, 1);
    if (currentIsFull && currentGasDetected) {
      lcd.print("FULL & GAS ALERT");
    } else if (currentGasDetected) {
      lcd.print("ALERT: BAD GAS! ");
    } else if (currentIsFull) {
      lcd.print("DUSTBIN IS FULL!");
    } else if (currentFillPercent >= 50) {
      lcd.print("STATUS: HALF    ");
    } else {
      lcd.print("STATUS: NORMAL  ");
    }
  }
}