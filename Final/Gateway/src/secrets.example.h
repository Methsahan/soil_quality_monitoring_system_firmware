// Copy to secrets.h (same folder) and fill in. secrets.h is git-ignored.
#pragma once
// Router Wi-Fi: set it on the gateway page (Internet Wi-Fi card). Optional first default:
#define WIFI_STA_SSID   ""
#define WIFI_STA_PASS   ""
#define CLOUD_HOST      "soil-health-dashboard.vercel.app"
#define CLOUD_PORT      443
#define CLOUD_TLS       1
#define CLOUD_KEY       ""      // INGEST_KEY of the Vercel project
#define CLOUD_BYPASS    ""      // Vercel: Settings > Deployment Protection > Protection Bypass for Automation
