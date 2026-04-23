// #include <zephyr/kernel.h>
// #include <zephyr/audio/dmic.h>
// #include <zephyr/bluetooth/bluetooth.h>
// #include <zephyr/bluetooth/conn.h>
// #include <bluetooth/services/nus.h>

// // Initialize the asynchronous logging module
// #include <zephyr/logging/log.h>
// LOG_MODULE_REGISTER(audio_streamer, LOG_LEVEL_INF);

// // ============================================================================
// // HARDWARE MICROPHONE CONFIGURATION
// // ============================================================================
// #define MAX_SAMPLE_RATE    16000
// #define SAMPLE_BIT_WIDTH   16
// #define BLOCK_SIZE_BYTES   240 
// // #define BLOCK_COUNT        16   // Deep buffer to absorb BLE stack jitter
// // Keep the buffer shallow to prevent real-time lag (Bufferbloat)
// #define BLOCK_COUNT        16

// K_MEM_SLAB_DEFINE(rx_mem_slab, BLOCK_SIZE_BYTES, BLOCK_COUNT, 4);
// const struct device *dmic_dev = DEVICE_DT_GET(DT_NODELABEL(pdm0));

// // ============================================================================
// // BLE STATE TRACKING
// // ============================================================================
// struct bt_conn *current_conn = NULL;

// // CRITICAL FLAG: This ensures we ONLY send data when the PC is actively listening.
// // This completely eliminates the -EINVAL (-22) errors.
// volatile bool pc_is_listening = false;

// static const struct bt_data ad[] = {
//     BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
//     BT_DATA(BT_DATA_NAME_COMPLETE, "Thingy53_Audio", 14),
// };

// // ============================================================================
// // BLUETOOTH CALLBACKS
// // ============================================================================

// // NUS Callback: Triggered when the central (PC) subscribes or unsubscribes
// static void nus_send_enabled_cb(enum bt_nus_send_status status) {
//     if (status == BT_NUS_SEND_STATUS_ENABLED) {
//         LOG_INF("PC subscribed to audio! Starting transmission...");
//         pc_is_listening = true;
//     } else {
//         LOG_INF("PC unsubscribed. Halting transmission.");
//         pc_is_listening = false;
//     }
// }

// // Map the NUS callback structure
// static struct bt_nus_cb nus_callbacks = {
//     .received = NULL, // We don't care about receiving data from the PC
//     .sent = NULL,     // We don't need to track individual packet success
//     .send_enabled = nus_send_enabled_cb,
// };

// static void connected(struct bt_conn *conn, uint8_t err) {
//     if (err) {
//         LOG_ERR("Connection failed (err %u)", err);
//         return;
//     }
//     current_conn = bt_conn_ref(conn);
//     LOG_INF("Connected to central. Waiting for MTU negotiation & subscription...");
//     // Reset state on new connection
//     pc_is_listening = false;
// }

// static void disconnected(struct bt_conn *conn, uint8_t reason) {
//     LOG_INF("Disconnected (reason %u). Returning to advertising...", reason);
//     if (current_conn) {
//         bt_conn_unref(current_conn);
//         current_conn = NULL;
//     }
//     pc_is_listening = false;
// }

// BT_CONN_CB_DEFINE(conn_callbacks) = {
//     .connected = connected,
//     .disconnected = disconnected,
// };

// // ============================================================================
// // MAIN LOOP
// // ============================================================================
// int main(void) {
//     LOG_INF("Thingy:53 Audio Streamer Booting (Optimized Version)...");

//     // 1. Initialize Microphone
//     struct pcm_stream_cfg stream = {
//         .pcm_rate = MAX_SAMPLE_RATE,
//         .pcm_width = SAMPLE_BIT_WIDTH,
//         .block_size = BLOCK_SIZE_BYTES,
//         .mem_slab = &rx_mem_slab,
//     };
    
//     struct dmic_cfg cfg = {
//         .io = { .min_pdm_clk_freq = 1000000, .max_pdm_clk_freq = 3500000, .min_pdm_clk_dc = 40, .max_pdm_clk_dc = 60 },
//         .streams = &stream,
//         .channel = { .req_chan_map_lo = dmic_build_channel_map(0, 0, PDM_CHAN_LEFT), .req_num_chan = 1, .req_num_streams = 1 },
//     };
    
//     if (dmic_configure(dmic_dev, &cfg) != 0) {
//         LOG_ERR("Failed to configure DMIC!");
//         return -1;
//     }
//     dmic_trigger(dmic_dev, DMIC_TRIGGER_START);

//     // 2. Initialize Bluetooth & NUS Service
//     bt_enable(NULL);
//     bt_nus_init(&nus_callbacks); // Pass our callback struct here!
    
//     struct bt_le_adv_param adv_param = BT_LE_ADV_PARAM_INIT(BT_LE_ADV_OPT_CONNECTABLE,
//                                                             BT_GAP_ADV_FAST_INT_MIN_2,
//                                                             BT_GAP_ADV_FAST_INT_MAX_2,
//                                                             NULL);
//     bt_le_adv_start(&adv_param, ad, ARRAY_SIZE(ad), NULL, 0);
//     LOG_INF("Advertising as 'Thingy53_Audio'...");

//     // 3. High-Performance Audio Streaming Loop
//     void *buffer;
//     uint32_t size;
//     uint32_t packets_sent = 0;
    
//     while (1) {
//         // Wait for exactly 240 bytes of audio from the hardware
//         int ret = dmic_read(dmic_dev, 0, &buffer, &size, SYS_FOREVER_MS);
        
//         if (ret == 0 && buffer != NULL) {
//             // ONLY attempt to send if the PC is actively subscribed.
//             // This acts as an automated valve, dropping audio when the PC isn't ready.
//             if (current_conn && pc_is_listening) {
                
//                 int send_err = bt_nus_send(current_conn, (uint8_t *)buffer, size);
                
//                 if (send_err == 0) {
//                     packets_sent++;
//                     // Non-blocking heartbeat every ~1 second (100 packets)
//                     if (packets_sent % 100 == 0) {
//                         LOG_DBG("Streaming healthy... (%u packets sent)", packets_sent);
//                     }
//                 }

//                 // CRITICAL: Silently ignore all expected bottlenecks.
//                 // -ENOMEM (-12): BLE radio is busy transmitting
//                 // -EINVAL (-22): PC is connected but not fully subscribed yet
//                 // -EMSGSIZE (-90): PC is connected but MTU is still 27 bytes
//                 else if (send_err != -ENOMEM && send_err != -EINVAL && send_err != -EMSGSIZE) {
//                     LOG_WRN("Unexpected TX Error: %d", send_err);
//                 }
//             }
            
//             // CRITICAL: Prevent memory leaks. Always free the block back to the slab pool.
//             k_mem_slab_free(&rx_mem_slab, buffer);
//         }
//     }
//     return 0;
// }