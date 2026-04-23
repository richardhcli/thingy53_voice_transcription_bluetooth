#include <zephyr/kernel.h>
#include <zephyr/audio/dmic.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <bluetooth/services/nus.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(audio_streamer, LOG_LEVEL_INF);

// ============================================================================
// RTOS THREAD PRIORITIES & STACKS
// ============================================================================
#define DMIC_THREAD_PRIORITY    2  // Highest Priority: Hard real-time audio ingestion
#define BLE_THREAD_PRIORITY     3  // Medium Priority: Network transmission
#define ML_THREAD_PRIORITY      7  // Lowest Priority: Heavy background math

K_THREAD_STACK_DEFINE(dmic_stack_area, 2048);
struct k_thread dmic_thread_data;

K_THREAD_STACK_DEFINE(ble_stack_area, 2048);
struct k_thread ble_thread_data;

// ============================================================================
// HARDWARE MICROPHONE & RING BUFFER CONFIGURATION
// ============================================================================
#define MAX_SAMPLE_RATE    16000
#define SAMPLE_BIT_WIDTH   16
#define BLOCK_SIZE_BYTES   240 

// MASSIVE RUNWAY: 100 blocks gives the system 750ms of physical buffer tolerance.
#define BLOCK_COUNT        100   

K_MEM_SLAB_DEFINE(rx_mem_slab, BLOCK_SIZE_BYTES, BLOCK_COUNT, 4);
const struct device *dmic_dev = DEVICE_DT_GET(DT_NODELABEL(pdm0));

// --- THE DECOUPLING QUEUE (RING BUFFER) ---
struct audio_msg {
    void *buffer;
    uint32_t size;
};
// Holds up to 80 messages. Leaves 20 blocks safely free for the Hardware ISR.
K_MSGQ_DEFINE(audio_queue, sizeof(struct audio_msg), 80, 4);

// ============================================================================
// BLE STATE
// ============================================================================
struct bt_conn *current_conn = NULL;
volatile bool pc_is_listening = false;

static const struct bt_data ad[] = {
    BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
    BT_DATA(BT_DATA_NAME_COMPLETE, "Thingy53_Audio", 14),
};

static void nus_send_enabled_cb(enum bt_nus_send_status status) {
    if (status == BT_NUS_SEND_STATUS_ENABLED) {
        LOG_INF("PC explicitly subscribed. Valve OPEN.");
        pc_is_listening = true;
    } else {
        LOG_INF("PC unsubscribed. Valve CLOSED.");
        pc_is_listening = false;
    }
}

static struct bt_nus_cb nus_callbacks = {
    .received = NULL,
    .sent = NULL,
    .send_enabled = nus_send_enabled_cb,
};

static void connected(struct bt_conn *conn, uint8_t err) {
    if (err) {
        LOG_ERR("Connection failed (err %u)", err);
        return;
    }
    current_conn = bt_conn_ref(conn);
    LOG_INF("Connected. Waiting for PC to negotiate MTU in background...");
    pc_is_listening = false;
}

static void disconnected(struct bt_conn *conn, uint8_t reason) {
    if (current_conn) {
        bt_conn_unref(current_conn);
        current_conn = NULL;
    }
    LOG_INF("Disconnected (reason %u). Valve CLOSED.", reason);
    pc_is_listening = false;
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
    .connected = connected,
    .disconnected = disconnected,
};

// ============================================================================
// MODULE 1: THE PRODUCER (HARD REAL-TIME AUDIO INGESTION)
// ============================================================================
void dmic_ingestion_thread(void *dummy1, void *dummy2, void *dummy3) {
    void *buffer;
    uint32_t size;
    struct audio_msg msg;
    
    LOG_INF("Producer Thread Active: DMIC Microphone waiting for audio...");

    while (1) {
        // Blocks at 0% CPU until exactly 240 bytes are ready from the hardware
        if (dmic_read(dmic_dev, 0, &buffer, &size, SYS_FOREVER_MS) == 0 && buffer != NULL) {
            
            msg.buffer = buffer;
            msg.size = size;

            // Attempt to push to the Ring Buffer Queue
            if (k_msgq_put(&audio_queue, &msg, K_NO_WAIT) != 0) {
                // THE QUEUE IS FULL! (Bluetooth thread is severely lagging behind)
                struct audio_msg oldest_msg;
                
                // Pop the oldest packet to make room
                if (k_msgq_get(&audio_queue, &oldest_msg, K_NO_WAIT) == 0) {
                    k_mem_slab_free(&rx_mem_slab, oldest_msg.buffer); 
                    // Instant debugging: User knows exactly when audio is lost
                    LOG_WRN("[DROP] Queue full. Dropped oldest 7.5ms audio block.");
                }
                
                // Now that space is cleared, push the newest audio frame
                k_msgq_put(&audio_queue, &msg, K_NO_WAIT);
            }
        } else {
            LOG_ERR("Hardware DMIC read failed!");
        }
    }
}

// ============================================================================
// MODULE 2: THE CONSUMER (BLUETOOTH TRANSMISSION)
// ============================================================================
void ble_tx_thread(void *dummy1, void *dummy2, void *dummy3) {
    struct audio_msg msg;
    uint32_t packets_sent = 0;

    LOG_INF("Consumer Thread Active: BLE Transmitter standing by...");

    while (1) {
        // Sleep efficiently until the Producer Thread puts a block in the queue
        k_msgq_get(&audio_queue, &msg, K_FOREVER);

        // Only transmit if the PC is actively requesting data
        if (current_conn && pc_is_listening) {
            int send_err = bt_nus_send(current_conn, (uint8_t *)msg.buffer, msg.size);
            
            // LOCAL SHOCK ABSORBER: If BLE stack is temporarily full, retry safely 
            // This loop does not freeze the microphone because they are separate threads!
            if (send_err == -ENOMEM) {
                for (int i = 0; i < 3; i++) {
                    k_msleep(2); // Yield 2ms to let the radio recover
                    send_err = bt_nus_send(current_conn, (uint8_t *)msg.buffer, msg.size);
                    if (send_err == 0) break;
                }
            }

            if (send_err == 0) {
                packets_sent++;
                if (packets_sent % 100 == 0) {
                    LOG_INF("[HEARTBEAT] Stream healthy: %u BLE packets sent.", packets_sent);
                }
            } 
            // Ignore normal setup errors (PC connected but MTU/Subscriptions not ready yet)
            else if (send_err != -EINVAL && send_err != -EMSGSIZE) {
                LOG_WRN("[DROP] BLE TX Error %d. Network choked, packet lost.", send_err);
            }
        }
        
        // CRITICAL: Always return the block to the slab pool once sent or dropped
        k_mem_slab_free(&rx_mem_slab, msg.buffer);
    }
}

// ============================================================================
// MAIN (ML / BACKGROUND THREAD)
// ============================================================================
int main(void) {
    LOG_INF("Thingy:53 RTOS Booting (3-Thread Ring Buffer Architecture)...");

    // 1. Demote the main thread so Audio/BLE always preempts it
    k_thread_priority_set(k_current_get(), ML_THREAD_PRIORITY);

    // 2. Initialize Microphone Hardware
    struct pcm_stream_cfg stream = {
        .pcm_rate = MAX_SAMPLE_RATE,
        .pcm_width = SAMPLE_BIT_WIDTH,
        .block_size = BLOCK_SIZE_BYTES,
        .mem_slab = &rx_mem_slab,
    };
    struct dmic_cfg cfg = {
        .io = { .min_pdm_clk_freq = 1000000, .max_pdm_clk_freq = 3500000, .min_pdm_clk_dc = 40, .max_pdm_clk_dc = 60 },
        .streams = &stream,
        .channel = {  .req_chan_map_lo = dmic_build_channel_map(0, 0, PDM_CHAN_LEFT), .req_num_chan = 1, .req_num_streams = 1, },
    };
    
    if (dmic_configure(dmic_dev, &cfg) != 0) {
        LOG_ERR("Failed to configure DMIC hardware!");
        return -1;
    }
    dmic_trigger(dmic_dev, DMIC_TRIGGER_START);

    // 3. Initialize BLE & Advertising (Using C++ Compatible Macro)
    bt_enable(NULL);
    bt_nus_init(&nus_callbacks);
    
    struct bt_le_adv_param adv_param = BT_LE_ADV_PARAM_INIT(BT_LE_ADV_OPT_CONNECTABLE,
                                                            BT_GAP_ADV_FAST_INT_MIN_2,
                                                            BT_GAP_ADV_FAST_INT_MAX_2,
                                                            NULL);
    bt_le_adv_start(&adv_param, ad, ARRAY_SIZE(ad), NULL, 0);
    LOG_INF("Advertising as 'Thingy53_Audio'...");

    // 4. Spawn the Decoupled Threads
    k_thread_create(&dmic_thread_data, dmic_stack_area,
                    K_THREAD_STACK_SIZEOF(dmic_stack_area),
                    dmic_ingestion_thread, NULL, NULL, NULL,
                    DMIC_THREAD_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&dmic_thread_data, "dmic_producer");

    k_thread_create(&ble_thread_data, ble_stack_area,
                    K_THREAD_STACK_SIZEOF(ble_stack_area),
                    ble_tx_thread, NULL, NULL, NULL,
                    BLE_THREAD_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&ble_thread_data, "ble_consumer");

    // 5. ML Loop (Placeholder for your Edge Impulse integration)
    while (1) {
        // run_classifier() will execute here safely without ever interrupting the stream
        k_msleep(1000); 
        LOG_INF("Main ML thread active...");
    }
    return 0;
}