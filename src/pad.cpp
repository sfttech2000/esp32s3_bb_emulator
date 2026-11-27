// BLE gamepad (HID over GATT) as a client, on its own task so the game never waits for the radio.
// Tested with the ShanWan Q36: its gamepad report (10 bytes) is
//   X Y Z Rz (sticks, 0x80 = centre) | hat (0 up .. 7, 0xFF none) | buttons lo | buttons hi | R2 | L2 | pad
//   lo: A 01, B 02, X 08, Y 10, L 40, R 80   hi: L2 01, R2 02, + 04, - 08   (Home is kept by the pad)
// The pad doesn't list its descriptors, so notifications are switched on by writing the CCCD
// (the handle right after each report value) by hand.
#include "pad.h"
#include <BLEDevice.h>

static volatile uint16_t buttons = 0;
static volatile bool connected = false;
static char name[32] = "";
static BLEAdvertisedDevice* found = nullptr;
static BLEClient* cl = nullptr;
static volatile bool enabled = true;

static void onReport(BLERemoteCharacteristic*, uint8_t* d, size_t len, bool) {
  if (len < 7) return;                                  // (the other report: media keys, ignored)
  uint16_t b = 0;
  switch (d[4]) {                                       // the d-pad (hat switch)
    case 0: b |= PAD_UP; break;
    case 1: b |= PAD_UP | PAD_RIGHT; break;
    case 2: b |= PAD_RIGHT; break;
    case 3: b |= PAD_DOWN | PAD_RIGHT; break;
    case 4: b |= PAD_DOWN; break;
    case 5: b |= PAD_DOWN | PAD_LEFT; break;
    case 6: b |= PAD_LEFT; break;
    case 7: b |= PAD_UP | PAD_LEFT; break;
  }
  if (d[0] < 0x40) b |= PAD_LEFT;                       // the left stick too, if the pad has one
  if (d[0] > 0xC0) b |= PAD_RIGHT;
  if (d[1] < 0x40) b |= PAD_UP;
  if (d[1] > 0xC0) b |= PAD_DOWN;
  uint8_t lo = d[5], hi = d[6];
  if (lo & 0x01) b |= PAD_A;
  if (lo & 0x02) b |= PAD_B;
  if (lo & 0x08) b |= PAD_X;
  if (lo & 0x10) b |= PAD_Y;
  if (lo & 0x40) b |= PAD_L;
  if (lo & 0x80) b |= PAD_R;
  if (hi & 0x01) b |= PAD_L2;
  if (hi & 0x02) b |= PAD_R2;
  if (hi & 0x04) b |= PAD_PLUS;
  if (hi & 0x08) b |= PAD_MINUS;
  buttons = b;
}

class Found : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice d) override {
    bool hid = d.haveServiceUUID() && d.isAdvertisingService(BLEUUID((uint16_t)0x1812));
    if (hid && !found) { found = new BLEAdvertisedDevice(d); BLEDevice::getScan()->stop(); }
  }
};

class Conn : public BLEClientCallbacks {
  void onConnect(BLEClient*) override {}
  void onDisconnect(BLEClient*) override { connected = false; buttons = 0; name[0] = 0; }
};

class Sec : public BLESecurityCallbacks {                // "just works" pairing: no PIN
  uint32_t onPassKeyRequest() override { return 0; }
  void onPassKeyNotify(uint32_t) override {}
  bool onConfirmPIN(uint32_t) override { return true; }
  bool onSecurityRequest() override { return true; }
  void onAuthenticationComplete(esp_ble_auth_cmpl_t) override {}
};

static bool connectTo(BLEAdvertisedDevice* dev) {
  if (!cl) { cl = BLEDevice::createClient(); cl->setClientCallbacks(new Conn()); }
  if (!cl->connect(dev)) return false;
  BLERemoteService* hid = cl->getService(BLEUUID((uint16_t)0x1812));
  if (!hid) { cl->disconnect(); return false; }
  hid->getCharacteristics();                           // (fills the list; two reports share one UUID,
  for (auto &kv : *hid->getCharacteristicsByHandle()) {  //  so walk them by handle)
    BLERemoteCharacteristic* c = kv.second;
    if (!c->getUUID().equals(BLEUUID((uint16_t)0x2A4D)) || !c->canNotify()) continue;
    c->registerForNotify(onReport);
    uint8_t on[2] = { 1, 0 };
    esp_ble_gattc_write_char_descr(cl->getGattcIf(), cl->getConnId(), c->getHandle() + 1, 2, on,
                                   ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NONE);
  }
  strncpy(name, dev->getName().c_str(), sizeof(name) - 1);
  connected = true;
  return true;
}

static void padTask(void*) {
  BLEDevice::init("");
  BLEDevice::setEncryptionLevel(ESP_BLE_SEC_ENCRYPT);
  BLEDevice::setSecurityCallbacks(new Sec());
  BLESecurity* sec = new BLESecurity();
  sec->setAuthenticationMode(ESP_LE_AUTH_BOND);
  sec->setCapability(ESP_IO_CAP_NONE);
  sec->setInitEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
  BLEScan* scan = BLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(new Found());
  scan->setActiveScan(true);
  for (;;) {
    if (!enabled) {
      if (connected && cl) cl->disconnect();
      if (found) { delete found; found = nullptr; }
      vTaskDelay(200);
      continue;
    }
    if (connected) { vTaskDelay(500); continue; }
    if (!found) { scan->start(3, false); scan->clearResults(); vTaskDelay(2000); continue; }   // look now and then
    if (!connectTo(found)) vTaskDelay(1000);
    delete found; found = nullptr;
  }
}

void padBegin() { xTaskCreatePinnedToCore(padTask, "pad", 6144, nullptr, 1, nullptr, 0); }
bool padConnected() { return connected; }
uint16_t padButtons() { return connected ? buttons : 0; }
const char* padName() { return name; }
void padSetEnabled(bool on) { enabled = on; }
bool padEnabled() { return enabled; }
