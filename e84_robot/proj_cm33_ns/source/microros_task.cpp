#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include <malloc.h>

extern "C" {
#include "FreeRTOS.h"
#include "task.h"
#include <rcl/rcl.h>
#include <rcl/error_handling.h>
#include <rclc/executor.h>
#include <rclc/rclc.h>
#include <rcutils/allocator.h>
#include <rmw_microros/rmw_microros.h>
#include <sensor_msgs/msg/compressed_image.h>
#include <std_msgs/msg/int32.h>
#include <std_msgs/msg/string.h>
#include "cybsp.h"
#include "m55_link.h"
#include "m55_mailbox.h"
}

#include "frame_store.hpp"

#pragma GCC diagnostic ignored "-Wunused-result"

/* ---- adjust for your network ---- */
#define AGENT_A 192
#define AGENT_B 168
#define AGENT_C 3
#define AGENT_D 13
#define AGENT_PORT 8888
#define ROS_DOMAIN_ID 0

extern "C" {
void microros_transport_init(uint8_t, uint8_t, uint8_t, uint8_t, uint16_t);
extern volatile uint32_t g_tx_pkts, g_tx_bytes, g_rx_pkts, g_rx_bytes, g_rx_max, g_rx_err;
}

#define TS() ((unsigned)(xTaskGetTickCount() * 1000u / configTICK_RATE_HZ))


/* ---- allocators on the FreeRTOS heap (8-byte header keeps alignment and size) ---- */
#define HDR 8u
static void *u_alloc(size_t size, void *)
{
    uint8_t *p = static_cast<uint8_t *>(pvPortMalloc(size + HDR));
    if (!p) { return NULL; }
    *reinterpret_cast<size_t *>(p) = size;
    return p + HDR;
}
static void u_free(void *ptr, void *)
{
    if (ptr) { vPortFree(static_cast<uint8_t *>(ptr) - HDR); }
}
static void *u_zalloc(size_t n, size_t size, void *st)
{
    void *p = u_alloc(n * size, st);
    if (p) { memset(p, 0, n * size); }
    return p;
}
static void *u_realloc(void *ptr, size_t size, void *st)
{
    if (!ptr) { return u_alloc(size, st); }
    size_t old = *reinterpret_cast<size_t *>(static_cast<uint8_t *>(ptr) - HDR);
    void *p = u_alloc(size, st);
    if (p) { memcpy(p, ptr, old < size ? old : size); u_free(ptr, st); }
    return p;
}
static void set_allocators(void)
{
    rcutils_allocator_t a = rcutils_get_zero_initialized_allocator();
    a.allocate = u_alloc;
    a.deallocate = u_free;
    a.reallocate = u_realloc;
    a.zero_allocate = u_zalloc;
    a.state = NULL;
    if (!rcutils_set_default_allocator(&a)) { printf("[uROS] set allocator failed\r\n"); }
}


/* ===== RGB LED command ===== */
static void led_cb(const void *msgin)
{
    const std_msgs__msg__Int32 *m = static_cast<const std_msgs__msg__Int32 *>(msgin);
    int32_t v = m->data;
    Cy_GPIO_Write(CYBSP_LED_RGB_RED_PORT,   CYBSP_LED_RGB_RED_PIN,
                  (v & 1) ? CYBSP_LED_STATE_ON : CYBSP_LED_STATE_OFF);
    Cy_GPIO_Write(CYBSP_LED_RGB_GREEN_PORT, CYBSP_LED_RGB_GREEN_PIN,
                  (v & 2) ? CYBSP_LED_STATE_ON : CYBSP_LED_STATE_OFF);
    Cy_GPIO_Write(CYBSP_LED_RGB_BLUE_PORT,  CYBSP_LED_RGB_BLUE_PIN,
                  (v & 4) ? CYBSP_LED_STATE_ON : CYBSP_LED_STATE_OFF);
    printf("[uROS %u ms] led_cmd = %d\r\n", TS(), (int)v);
}

/* ===== camera frames ===== */
#define RX_DATA_CAP     (16 * 1024)   /* message buffer given to the deserializer */
#define FRAME_SLOT_SIZE M55_MBX_PAYLOAD_MAX
#define NSLOTS          3

struct FreeRtosLock {
    FreeRtosLock()  { taskENTER_CRITICAL(); }
    ~FreeRtosLock() { taskEXIT_CRITICAL(); }
};
using Store = FrameStore<FRAME_SLOT_SIZE, NSLOTS, FreeRtosLock>;
static Store g_store;


/* ===== heartbeat: state + reporting task in one place ===== */
#define HEARTBEAT 1

#if defined(HEARTBEAT)
class Heartbeat {
public:
    explicit Heartbeat(const Store &store) : store_(store) {}

    /* cheap setters, called from the other tasks */
    void progress(int p)           { progress_ = p; }
    void count_restart()           { ++restarts_; }
    void note_gap(uint32_t gap_ms) { if (gap_ms > gap_max_) { gap_max_ = gap_ms; } }

    /* convenience: create the task (also records which task to report stack use for) */
    bool start(TaskHandle_t watched,
               uint16_t stack_words = 1024,
               UBaseType_t prio = tskIDLE_PRIORITY + 1)
    {
        watched_ = watched;
        return xTaskCreate(&Heartbeat::task_entry, "hb", stack_words, this, prio, NULL) == pdPASS;
    }

    /* The method you can hand straight to xTaskCreate. Static = no hidden 'this';
     * the object arrives as pvParameters. */
    static void task_entry(void *self) { static_cast<Heartbeat *>(self)->run(); }

private:
    static constexpr uint32_t kPeriodMs = 5000;

    void run()
    {
        for (;;) {
            report();
            vTaskDelay(pdMS_TO_TICKS(kPeriodMs));
        }
    }

    void report()
    {
#if defined(LOG_HEARTBEAT)
        const Store::Stats st = store_.stats();
        printf("[hb %u ms] prog=%d rx=%" PRIu32 "/%" PRIu32 " max=%" PRIu32 " err=%" PRIu32
               " tx=%" PRIu32 "/%" PRIu32 " frames=%" PRIu32 "\r\n",
               TS(), (int)progress_, g_rx_pkts, g_rx_bytes, g_rx_max, g_rx_err,
               g_tx_pkts, g_tx_bytes, st.received);

        struct mallinfo mi = mallinfo();
        printf("[hb2] heap used=%u arena=%u restarts=%" PRIu32 " gap_max=%" PRIu32
               " stk_uros=%u stk_hb=%u\r\n",
               (unsigned)mi.uordblks, (unsigned)mi.arena, restarts_, gap_max_,
               (unsigned)uxTaskGetStackHighWaterMark(watched_),
               (unsigned)uxTaskGetStackHighWaterMark(NULL));
#endif
        gap_max_ = 0;
    }

    const Store      &store_;
    TaskHandle_t      watched_ = NULL;
    volatile int      progress_ = 0;
    volatile uint32_t restarts_ = 0;
    volatile uint32_t gap_max_  = 0;
};
#else
/* heartbeat compiled out: same interface, no code, so call sites need no #ifdefs */
class Heartbeat {
public:
    explicit Heartbeat(const Store &) {}
    void progress(int) {}
    void count_restart() {}
    void note_gap(uint32_t) {}
    bool start(TaskHandle_t, uint16_t = 0, UBaseType_t = 0) { return true; }
    static void task_entry(void *) {}
};
#endif

static Heartbeat g_hb(g_store);


/* Owns the static message memory the deserializer writes into, and feeds the store. */
class ImageRx {
public:
    void init()
    {
        memset(&msg_, 0, sizeof(msg_));
        msg_.header.frame_id.data     = frame_id_;
        msg_.header.frame_id.capacity = sizeof(frame_id_);
        msg_.format.data              = format_;
        msg_.format.capacity          = sizeof(format_);
        msg_.data.data                = data_;
        msg_.data.capacity            = sizeof(data_);
    }
    sensor_msgs__msg__CompressedImage *msg() { return &msg_; }

    void on_image(const sensor_msgs__msg__CompressedImage &m)
    {
        const uint32_t now = TS();
        if (last_ms_) { g_hb.note_gap(now - last_ms_); }
        last_ms_ = now;
        g_store.push(m.data.data, static_cast<uint32_t>(m.data.size), now);
    }
private:
    sensor_msgs__msg__CompressedImage msg_;
    uint8_t  data_[RX_DATA_CAP];
    char     format_[16];
    char     frame_id_[32];
    uint32_t last_ms_ = 0;
};
static ImageRx g_imgrx;

static void img_cb(const void *msgin)
{
    g_imgrx.on_image(*static_cast<const sensor_msgs__msg__CompressedImage *>(msgin));
}


/* ===== stand-in consumer ===== */
#define SIM_INFER_MS 600   /* try 0, 100, 300, 600 */

static void consumer_task(void *)
{
    m55_link_init();
    for (;;) {
        m55_link_poll();
        if (!m55_link_ready()) {
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        auto lease = g_store.lease();
        if (!lease) {
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        (void)m55_link_send(lease.frame().data, lease.frame().len);
    }
}

/* ===== one agent session, owned by an object ===== */
#define STEP(call, next)                                                       \
    do { rcl_ret_t rc_ = (call);                                               \
         if (rc_ != RCL_RET_OK) {                                              \
             printf("[uROS] %s failed: %d\r\n", #call, (int)rc_); return false; } \
         stage_ = (next); } while (0)

class Session {
public:
    Session() = default;
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;
    bool init();    /* false on any failure; the destructor still cleans up what exists */
    void run();     /* publishes and spins until the agent is lost */

private:
    enum Stage : uint8_t { kNone, kOpts, kSupport, kNode, kPub, kLedSub, kImgSub, kExec, kLabelsPub };
    Stage stage_ = kNone;
    rcl_allocator_t     alloc_{};
    rcl_init_options_t  opts_{};
    rclc_support_t      support_{};
    rcl_node_t          node_{};
    rcl_publisher_t     pub_{};
    rcl_publisher_t     labels_pub_{};
    rcl_subscription_t  led_sub_{};
    rcl_subscription_t  img_sub_{};
    rclc_executor_t     exec_{};
    std_msgs__msg__Int32 cmd_msg_{};
    std_msgs__msg__String labels_msg_{};
    char                labels_buffer_[M55_LINK_JSON_CAPACITY]{};
    uint32_t            labels_serial_seen_ = 0;
    bool                labels_failure_reported_ = false;
    void publish_pending_labels();
};

bool Session::init()
{
    alloc_ = rcl_get_default_allocator();
    opts_  = rcl_get_zero_initialized_init_options();

    STEP(rcl_init_options_init(&opts_, alloc_), kOpts);
    STEP(rcl_init_options_set_domain_id(&opts_, ROS_DOMAIN_ID), kOpts);
    rmw_uros_options_set_client_key(0x50534538,   /* 'PSE8', unique per client */
                                    rcl_init_options_get_rmw_init_options(&opts_));

    g_hb.progress(1);
    STEP(rclc_support_init_with_options(&support_, 0, NULL, &opts_, &alloc_), kSupport);
    STEP(rclc_node_init_default(&node_, "pse84_node", "", &support_), kNode);
    STEP(rclc_publisher_init_default(&pub_, &node_,
         ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, Int32), "pse84/counter"), kPub);
    printf("[uROS] publishing on /pse84/counter\r\n");

    STEP(rclc_subscription_init_default(&led_sub_, &node_,
         ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, Int32), "pse84/led_cmd"), kLedSub);
    STEP(rclc_subscription_init_default(&img_sub_, &node_,
         ROSIDL_GET_MSG_TYPE_SUPPORT(sensor_msgs, msg, CompressedImage),
         "esp32/camera/image_raw/compressed"), kImgSub);

    STEP(rclc_executor_init(&exec_, &support_.context, 2, &alloc_), kExec);
    STEP(rclc_executor_add_subscription(&exec_, &led_sub_, &cmd_msg_, &led_cb, ON_NEW_DATA), kExec);
    printf("[uROS] subscribed to /pse84/led_cmd\r\n");
    STEP(rclc_executor_add_subscription(&exec_, &img_sub_, g_imgrx.msg(), &img_cb, ON_NEW_DATA), kExec);
    printf("[uROS] subscribed to /esp32/camera/image_raw/compressed\r\n");
    labels_msg_.data.data = labels_buffer_;
    labels_msg_.data.size = 0;
    labels_msg_.data.capacity = sizeof labels_buffer_;
    STEP(rclc_publisher_init_default(&labels_pub_, &node_,
         ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, String), "pse84/labels"), kLabelsPub);
    printf("[uROS] publishing on /pse84/labels\r\n");
    g_hb.progress(2);
    return true;
}

/*
 * Publish the newest CM55 result if there is one that has not been sent yet. This runs on the
 * micro-ROS task, which is the only task allowed to use the publishers. A failed publish is
 * reported once per run of failures; the counter publisher in run() already detects a lost agent.
 */
void Session::publish_pending_labels()
{
    const size_t length = m55_link_take_result_json(labels_buffer_, sizeof labels_buffer_, &labels_serial_seen_);
    if (length == 0u) {
        return;
    }
    labels_msg_.data.size = length;
    if (rcl_publish(&labels_pub_, &labels_msg_, NULL) != RCL_RET_OK) {
        if (!labels_failure_reported_) {
            labels_failure_reported_ = true;
            printf("[uROS] publishing a label result failed\r\n");
        }
    } else {
        labels_failure_reported_ = false;
    }
}

void Session::run()
{
    std_msgs__msg__Int32 msg{};
    uint32_t last_frames = 0;

    for (;;) {
        g_hb.progress(10);
        if (rcl_publish(&pub_, &msg, NULL) != RCL_RET_OK) { return; }
        g_hb.progress(11);
        msg.data++;
        if ((msg.data % 10) == 0) {
            g_hb.progress(14);
            if (rmw_uros_ping_agent(200, 2) != RMW_RET_OK) {
                printf("[uROS %u ms] agent lost\r\n", TS());
                return;
            }
            g_hb.progress(15);
        }

        /* pause while also handling commands and frames */
        const TickType_t t0 = xTaskGetTickCount();
        g_hb.progress(12);
        while ((xTaskGetTickCount() - t0) < pdMS_TO_TICKS(1000)) {
            (void)rclc_executor_spin_some(&exec_, RCL_MS_TO_NS(20));
            publish_pending_labels();
        }
        g_hb.progress(13);

        const Store::Stats st = g_store.stats();
        printf("[img %u ms] frames=%" PRIu32 " (+%" PRIu32 "/s) bytes=%" PRIu32
               " too_big=%" PRIu32 " used=%" PRIu32 " dropped=%" PRIu32 "\r\n",
               TS(), st.received, st.received - last_frames, st.bytes,
               st.too_big, st.used, st.dropped);
        last_frames = st.received;
    }
}

Session::~Session()
{
    g_hb.progress(20);
    g_hb.count_restart();
    /* newest first, mirroring creation order */
    if (stage_ >= kLabelsPub) { (void)rcl_publisher_fini(&labels_pub_, &node_); }
    if (stage_ >= kExec)    { (void)rclc_executor_fini(&exec_); }
    if (stage_ >= kImgSub)  { (void)rcl_subscription_fini(&img_sub_, &node_); }
    if (stage_ >= kLedSub)  { (void)rcl_subscription_fini(&led_sub_, &node_); }
    if (stage_ >= kPub)     { (void)rcl_publisher_fini(&pub_, &node_); }
    if (stage_ >= kNode)    { (void)rcl_node_fini(&node_); }
    if (stage_ >= kSupport) { (void)rclc_support_fini(&support_); }
    if (stage_ >= kOpts)    { (void)rcl_init_options_fini(&opts_); }
}

/* ===== the main task ===== */
static void microros_task(void *)
{
    printf("[uROS] task started\r\n");
    set_allocators();
    g_imgrx.init();

    vTaskDelay(pdMS_TO_TICKS(1000));
    printf("[uROS] network ready\r\n");

    for (;;) {
        microros_transport_init(AGENT_A, AGENT_B, AGENT_C, AGENT_D, AGENT_PORT);
        printf("[uROS %u ms] pinging agent\r\n", TS());

        if (rmw_uros_ping_agent(500, 5) != RMW_RET_OK) {
            printf("[uROS] agent not reachable, retrying\r\n");
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        printf("[uROS] agent reachable\r\n");
        g_hb.progress(0);

        {
            Session s;                  /* one agent session */
            if (s.init()) { s.run(); }
        }                               /* ~Session runs here on every path */

        printf("[uROS] session ended, restarting\r\n");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

extern "C" void microros_start(void)
{
    TaskHandle_t uros = NULL;
    /* 4096 words = 16 KB stack */
    xTaskCreate(microros_task, "uROS", 4096, NULL, tskIDLE_PRIORITY + 2, &uros);
#if defined(HEARTBEAT)
    g_hb.start(uros);
#endif
    xTaskCreate(consumer_task, "cons", 1024, NULL, tskIDLE_PRIORITY + 1, NULL);
}

/* ===== FreeRTOS fault hooks (must have C linkage) ===== */
volatile char g_fault_name[configMAX_TASK_NAME_LEN];
volatile int  g_fault_kind;   /* 1 = stack overflow, 2 = malloc failed */

extern "C" void vApplicationStackOverflowHook(TaskHandle_t, char *pcTaskName)
{
    g_fault_kind = 1;
    strncpy((char *)g_fault_name, pcTaskName, sizeof(g_fault_name) - 1);
    Cy_GPIO_Write(CYBSP_LED_RGB_RED_PORT, CYBSP_LED_RGB_RED_PIN, CYBSP_LED_STATE_ON);
    printf("\r\n*** STACK OVERFLOW: %s ***\r\n", pcTaskName);   /* may not appear */
    for (;;) { }
}

extern "C" void vApplicationMallocFailedHook(void)
{
    g_fault_kind = 2;
    Cy_GPIO_Write(CYBSP_LED_RGB_BLUE_PORT, CYBSP_LED_RGB_BLUE_PIN, CYBSP_LED_STATE_ON);
    printf("\r\n*** MALLOC FAILED ***\r\n");                   /* may not appear */
    { struct mallinfo mi = mallinfo();
      printf("[heap] arena=%u used=%u free=%u top_free=%u\r\n",
             (unsigned)mi.arena, (unsigned)mi.uordblks, (unsigned)mi.fordblks, (unsigned)mi.keepcost); }
    for (;;) { }
}
