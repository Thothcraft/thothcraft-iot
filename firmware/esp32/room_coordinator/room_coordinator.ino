// Dedicated ESP32-C6 Zigbee coordinator. Build with Arduino-ESP32 3.3.5 ZCZR.
#include <Zigbee.h>
#ifndef ZIGBEE_MODE_ZCZR
#error Select Zigbee Coordinator/Router and the Zigbee ZCZR partition scheme
#endif

struct Reading {
  uint16_t address;
  uint8_t endpoint;
  uint16_t cluster;
  uint8_t value;
};
static QueueHandle_t readings;
static QueueHandle_t departures;
static constexpr uint8_t sourceEP = 1;
static uint32_t joinUntil;

class RoomSwitch : public ZigbeeSwitch {
public:
  RoomSwitch() : ZigbeeSwitch(sourceEP) {
    esp_zb_cluster_list_add_level_cluster(_cluster_list, esp_zb_level_cluster_create(nullptr),
                                          ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE);
  }
  void zbAttributeRead(uint16_t cluster, const esp_zb_zcl_attribute_t *attribute, uint8_t ep,
                       esp_zb_zcl_addr_t src) override {
    if (attribute->id != 0 || !attribute->data.value) return;
    if (cluster != ESP_ZB_ZCL_CLUSTER_ID_ON_OFF && cluster != ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL) return;
    Reading r{src.u.short_addr, ep, cluster, *static_cast<uint8_t *>(attribute->data.value)};
    xQueueSend(readings, &r, 0);
  }
};
static RoomSwitch control;

static String identity(const zb_device_params_t &d) {
  char key[21];
  for (int i = 0; i < 8; ++i) snprintf(key + 2*i, 3, "%02x", d.ieee_addr[7-i]);
  snprintf(key + 16, 5, ":%u", d.endpoint);
  return String(key);
}

static bool readLevel(zb_device_params_t &d, int percent) {
  esp_zb_zcl_move_to_level_cmd_t cmd{};
  cmd.zcl_basic_cmd.src_endpoint = sourceEP;
  cmd.zcl_basic_cmd.dst_endpoint = d.endpoint;
  cmd.zcl_basic_cmd.dst_addr_u.addr_short = d.short_addr;
  cmd.address_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT;
  cmd.level = (percent * 254 + 50) / 100;
  cmd.transition_time = 0;
  esp_zb_lock_acquire(portMAX_DELAY);
  esp_zb_zcl_level_move_to_level_cmd_req(&cmd);
  esp_zb_lock_release();
  delay(200);
  esp_zb_zcl_read_attr_cmd_t req{};
  req.zcl_basic_cmd = cmd.zcl_basic_cmd;
  req.address_mode = cmd.address_mode;
  req.clusterID = ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL;
  uint16_t id = 0;
  req.attr_number = 1;
  req.attr_field = &id;
  esp_zb_lock_acquire(portMAX_DELAY);
  esp_zb_zcl_read_attr_cmd_req(&req);
  esp_zb_lock_release();
  return true;
}

static void departed(esp_zb_zdp_status_t status, void *ctx) {
  if (status == ESP_ZB_ZDP_STATUS_SUCCESS) {
    uint32_t key = (uintptr_t)ctx;
    xQueueSend(departures, &key, 0);
  }
}

static String handle(const String &op, const String &id, int value) {
  const String failed = "{\"ok\":false}";
  if (!Zigbee.connected()) return failed;
  if (op == "open" || op == "close") {
    bool enable = op == "open";
    esp_zb_lock_acquire(portMAX_DELAY);
    esp_err_t err = enable ? esp_zb_bdb_open_network(60) : esp_zb_bdb_close_network();
    esp_zb_lock_release();
    if (err != ESP_OK) return failed;
    joinUntil = enable ? millis()+60000 : 0;
    return "{\"ok\":true}";
  }
  zb_device_params_t match{};
  String list = "[";
  esp_zb_lock_acquire(portMAX_DELAY);
  for (auto *d : control.getBoundDevices()) {
    if (!d || !d->endpoint) continue;
    String key = identity(*d);
    if (key == id) {
      match = *d;
      match.short_addr = esp_zb_address_short_by_ieee(match.ieee_addr);
    }
    if (list.length() > 1) list += ",";
    list += "\"" + key + "\"";
  }
  esp_zb_lock_release();
  if (op == "list") {
    int32_t left = joinUntil ? (int32_t)(joinUntil - millis()) : 0;
    return "{\"ok\":true,\"joining\":" + String(left > 0 ? (left+999)/1000 : 0) + ",\"devices\":" + list + "]}";
  }
  if (!match.endpoint || !match.short_addr || match.short_addr >= 0xfff8) return failed;
  String ok = "{\"ok\":true,\"id\":\"" + id + "\"";
  if (op == "remove") {
    esp_zb_zdo_mgmt_leave_req_param_t leave{};
    leave.dst_nwk_addr = match.short_addr;
    memcpy(leave.device_address, match.ieee_addr, 8);
    const uint32_t ticket = esp_random();
    xQueueReset(departures);
    esp_zb_lock_acquire(portMAX_DELAY);
    esp_zb_zdo_device_leave_req(&leave, departed, (void *)(uintptr_t)ticket);
    esp_zb_lock_release();
    uint32_t result;
    if (!xQueueReceive(departures, &result, pdMS_TO_TICKS(3500)) || result != ticket) return failed;
    esp_zb_lock_acquire(portMAX_DELAY);
    control.removeBoundDevice(match.endpoint, match.ieee_addr);
    esp_zb_lock_release();
    return ok + "}";
  }
  xQueueReset(readings);
  bool level = op == "level";
  if (level) {
    if (value < 1 || value > 100) return failed;
    readLevel(match, value);
  } else {
    if (op == "power") {
      if (value == 1) control.lightOn(match.endpoint, match.short_addr);
      else if (value == 0) control.lightOff(match.endpoint, match.short_addr);
      else return failed;
      delay(200);
    } else if (op != "read") return failed;
    control.getLightState(match.endpoint, match.short_addr);
  }
  uint32_t start = millis();
  Reading r;
  while (millis()-start < 3500) {
    if (!xQueueReceive(readings, &r, pdMS_TO_TICKS(100))) continue;
    if (r.address != match.short_addr || r.endpoint != match.endpoint) continue;
    if (level && r.cluster == ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL && r.value != 255)
      return ok + ",\"level\":" + String((r.value * 100 + 127)/254) + "}";
    if (!level && r.cluster == ESP_ZB_ZCL_CLUSTER_ID_ON_OFF && r.value <= 1)
      return ok + (r.value ? ",\"power\":true}" : ",\"power\":false}");
  }
  return failed;
}

void setup() {
  Serial.begin(115200);
  readings = xQueueCreate(8, sizeof(Reading));
  departures = xQueueCreate(2, sizeof(uint32_t));
  control.allowMultipleBinding(true);
  Zigbee.addEndpoint(&control);
  Zigbee.setRebootOpenNetwork(0);
  if (!Zigbee.begin(ZIGBEE_COORDINATOR)) return;
  while (!Zigbee.connected()) delay(50);
  Zigbee.closeNetwork();
}

void loop() {
  if (!Serial.available()) { delay(5); return; }
  char line[96]{}, seq[13]{}, op[10]{}, id[21]{};
  int value = -1;
  Serial.readBytesUntil('\n', line, sizeof(line)-1);
  int n = sscanf(line, "TC1 %12[0-9a-f] %9s %20[0-9a-f:] %d", seq, op, id, &value);
  if (n >= 2 && strlen(seq) == 12)
    Serial.printf("TC1 %s %s\n", seq, handle(op, id, value).c_str());
}
