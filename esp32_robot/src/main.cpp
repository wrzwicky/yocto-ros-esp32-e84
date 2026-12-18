#include <Arduino.h>
#include <WiFi.h>
#include <micro_ros_platformio.h>
#include <esp_camera.h>
#include <esp_wifi.h>
#include <rcl/rcl.h>
#include <rclc/rclc.h>
#include <rosidl_runtime_c/string_functions.h>
#include <sensor_msgs/msg/compressed_image.h>

#define PWDN_GPIO_NUM  -1
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM  10
#define SIOD_GPIO_NUM  40
#define SIOC_GPIO_NUM  39

#define Y9_GPIO_NUM    48
#define Y8_GPIO_NUM    11
#define Y7_GPIO_NUM    12
#define Y6_GPIO_NUM    14
#define Y5_GPIO_NUM    16
#define Y4_GPIO_NUM    18
#define Y3_GPIO_NUM    17
#define Y2_GPIO_NUM    15
#define VSYNC_GPIO_NUM 38
#define HREF_GPIO_NUM  47
#define PCLK_GPIO_NUM  13

char ssid[] = "ZwickyNet";
char password[] = "4849942592";
IPAddress agent_ip(192, 168, 3, 13);
size_t agent_port = 8888;

rcl_publisher_t publisher;
sensor_msgs__msg__CompressedImage img_msg;
rclc_support_t support;
rcl_allocator_t allocator;
rcl_node_t node;

// Keep below 22.4 KB (16 * 1400 MTU in colcon.meta)
uint8_t jpeg_buffer[22000];
bool system_ready = false;

#define RCCHECK(fn) { \
  rcl_ret_t temp_rc = fn; \
  if ((temp_rc != RCL_RET_OK)) { \
    Serial.printf("[ERROR] %s failed with status %d\n", #fn, (int)temp_rc); \
    return; \
  } \
}

void setup() {
  Serial.begin(115200);
  setCpuFrequencyMhz(80);
  delay(1500); // Give Windows USB CDC time to enumerate after reset
  Serial.println("\n=== ESP32-S3 micro-ROS Camera Boot ===");
  Serial.printf("[MEM] Free Heap: %u | Free PSRAM: %u\n", ESP.getFreeHeap(), ESP.getFreePsram());

  // 1. Clean Wi-Fi reset before connecting
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true);
  delay(200);

  Serial.printf("[WIFI] Connecting to %s -> Agent %s:%u...\n", ssid, agent_ip.toString().c_str(), (unsigned)agent_port);
  set_microros_wifi_transports(ssid, password, agent_ip, agent_port);
  esp_wifi_set_ps(WIFI_PS_NONE);
  WiFi.setTxPower(WIFI_POWER_11dBm);
  Serial.printf("[WIFI] Connected! Local IP: %s\n", WiFi.localIP().toString().c_str());

  // 2. Initialize Camera
  camera_config_t config = {};
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;

  config.xclk_freq_hz = 10000000;
  config.ledc_timer = LEDC_TIMER_0;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size = FRAMESIZE_QVGA;
  config.jpeg_quality = 15;
  config.fb_count = 1;
  config.fb_location = psramFound() ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;

  esp_err_t camera_result = esp_camera_init(&config);
  if (camera_result != ESP_OK) {
    Serial.printf("[CAM] Camera init failed: 0x%x\n", camera_result);
    return;
  }
  Serial.println("[CAM] Camera initialized successfully");

  sensor_t * s = esp_camera_sensor_get();
  if (s) {
    s->set_whitebal(s, 1);       // Enable Auto White Balance (0 = disable, 1 = enable)
    s->set_awb_gain(s, 1);       // Enable AWB Gain (required for indoor lighting correction)
    s->set_wb_mode(s, 0);        // 0 = Auto, 1 = Sunny, 2 = Cloudy, 3 = Office, 4 = Home
    s->set_exposure_ctrl(s, 1);  // Enable Auto Exposure
    s->set_aec2(s, 1);           // Enable DSP Auto Exposure
    s->set_gain_ctrl(s, 1);      // Enable Auto Gain Control
  }
  Serial.println("[CAM] Camera auto-color initialized");

  // 3. Ping micro-ROS agent
  allocator = rcl_get_default_allocator();
  rcl_init_options_t init_options = rcl_get_zero_initialized_init_options();
  RCCHECK(rcl_init_options_init(&init_options, allocator));
  rmw_init_options_t* rmw_options = rcl_init_options_get_rmw_init_options(&init_options);
  RCCHECK(rmw_uros_options_set_client_key(esp_random(), rmw_options));

  Serial.println("[ROS] Pinging micro-ROS agent...");
  while (rmw_uros_ping_agent(500, 1) != RMW_RET_OK) {
    Serial.print(".");
    delay(500);
  }
  Serial.println("\n[ROS] Agent responded!");

  // 4. Create node & publisher
  RCCHECK(rclc_support_init_with_options(&support, 0, NULL, &init_options, &allocator));
  RCCHECK(rclc_node_init_default(&node, "esp32_cam_node", "", &support));
  RCCHECK(rclc_publisher_init_default(
    &publisher,
    &node,
    ROSIDL_GET_MSG_TYPE_SUPPORT(sensor_msgs, msg, CompressedImage),
    "/esp32/camera/image_raw/compressed"
  ));

  // 5. Properly initialize CompressedImage message (including header.frame_id!)
  sensor_msgs__msg__CompressedImage__init(&img_msg);
  rosidl_runtime_c__String__assign(&img_msg.header.frame_id, "camera_frame");
  rosidl_runtime_c__String__assign(&img_msg.format, "jpeg");
  img_msg.data.data = jpeg_buffer;
  img_msg.data.capacity = sizeof(jpeg_buffer);

  system_ready = true;
  Serial.println("[ROS] Setup complete! Streaming frames...");
}

void loop() {
  if (!system_ready) {
    delay(1000);
    return;
  }

  static uint32_t frame_count = 0;
  camera_fb_t * fb = esp_camera_fb_get();
  if (!fb) {
    Serial.println("[CAM] Failed to capture frame");
    delay(200);
    return;
  }

  if (fb->len <= sizeof(jpeg_buffer)) {
    int64_t now_ns = rmw_uros_epoch_nanos();
    img_msg.header.stamp.sec = now_ns / 1000000000LL;
    img_msg.header.stamp.nanosec = now_ns % 1000000000LL;

    memcpy(img_msg.data.data, fb->buf, fb->len);
    img_msg.data.size = fb->len;

    rcl_ret_t rc = rcl_publish(&publisher, &img_msg, NULL);
    if (++frame_count % 10 == 0) {
      Serial.printf("[PUB] Frame %u | Size: %u bytes | rc=%d\n", frame_count, (unsigned)fb->len, (int)rc);
    }
  } else {
    Serial.printf("[WARN] Frame skipped (size %u > buffer %u)\n", (unsigned)fb->len, (unsigned)sizeof(jpeg_buffer));
  }

  esp_camera_fb_return(fb);
  delay(200);
}
