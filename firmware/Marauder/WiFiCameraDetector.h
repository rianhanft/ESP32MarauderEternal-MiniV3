#ifndef WIFI_CAMERA_DETECTOR_H
#define WIFI_CAMERA_DETECTOR_H

#include <stdint.h>

namespace WiFiCameraDetector {

constexpr uint8_t MAX_DEAUTH_TARGETS = 32;

// Selects which detected device class a detector run operates on. The default
// (0) preserves the original behavior: every camera-type candidate is shown.
// Doorbell is a subset of the camera-type population split out so an operator
// can scope a scan to one class. Listening (smart speakers / mic devices) and
// baby monitors are never deauth targets: baby-monitor deauth has been removed
// entirely, and baby-classed devices are actively excluded from every deauth
// plan, so this device cannot be used to knock a baby monitor offline.
enum DeviceClassFilter : uint8_t {
  FILTER_CAMERAS_ALL = 0,  // every camera-type candidate (original behavior)
  FILTER_DOORBELL    = 1,  // doorbell-classed candidates only
  FILTER_BABY        = 2,  // RETIRED: baby-monitor deauth removed; never launched
  FILTER_LISTENING   = 3,  // always-listening / mic devices (smart speakers)
  FILTER_TV          = 4,  // smart TVs / streaming devices
  FILTER_AMAZON      = 5,  // vendor-scoped: ANY Amazon device (Echo, Fire TV,
                           // Kindle, tablets) by OUI or SSID, across classes
  FILTER_PROJECTOR   = 6,  // projectors & wireless-presentation / screen-cast
                           // devices, by dedicated OUI or SSID signature
  FILTER_ALL         = 7   // EVERY client station on every AP, regardless of
                           // vendor -- the fingerprint-free fallback for a
                           // device (e.g. a randomized-MAC Fire TV / camera)
                           // that no OUI or SSID signature can identify. Each
                           // row shows the device's AP network name so the
                           // operator can pick their own device by network.
};

struct DeauthLink {
  uint8_t camera[6];
  uint8_t bssid[6];
  uint8_t destination[6];
  uint8_t channel;
  char ssid[20];       // AP network name, resolved from its beacon (for display)
  uint32_t txSuccess;
  uint32_t txFailed;
};

struct DeauthTarget {
  DeauthLink links[MAX_DEAUTH_TARGETS];
  uint8_t count;
  char vendor[12];
  bool sameBrand;
  bool includesApScope;
  bool apOnly;
  bool babyMonitor;  // target set includes a baby monitor; the operator
                     // confirmed an extra bulk-scope warning if set
  bool allFound;     // cross-AP sweep: every detected device of the class,
                     // regardless of which AP / network / vendor it sits on
  bool follow;       // single-device lockdown: chase this MAC across APs/bands
                     // (sniff-and-inject), instead of pinning to one BSSID
};

// Passively identifies Wi-Fi camera candidates from camera-specific OUIs,
// recognizable camera-brand SSIDs, and clients of fingerprinted hidden Eufy
// HomeBase networks. It does not transmit or claim that a match proves the
// device's role.
// fromSerial = launched over the serial CLI (web remote): stream the candidate
// list to Serial every ~2s and exit on any serial input (web Stop). On-device
// launches pass false and behave exactly as before.
// classFilter restricts the visible candidate list to one DeviceClassFilter
// value; the default shows every camera-type candidate, as before.
void run(bool fromSerial = false, uint8_t classFilter = FILTER_CAMERAS_ALL);

// Passively discovers candidates of the requested class and asks the operator
// to select either one candidate or all link-ready candidates of the same
// detected brand, then explicitly confirm the scope. Baby monitors never
// appear as targets and are excluded from every plan. No frame is transmitted
// by this function.
bool selectDeauthTarget(DeauthTarget& target,
                        uint8_t classFilter = FILTER_CAMERAS_ALL);

// Hidden-camera hunt: passively finds Wi-Fi cameras, lets the operator pick one,
// then shows a live signal-strength "getting warmer" meter (bar + WARMER/COLDER)
// so the camera can be physically located by walking toward a stronger signal.
// Receive-only: no frame is transmitted.
void huntCamera(uint8_t classFilter = FILTER_CAMERAS_ALL);

}  // namespace WiFiCameraDetector

#endif
