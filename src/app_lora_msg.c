#include <string.h>
#include <stdbool.h>
#include <stdio.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "smtc_rac_api.h"
#include "app_lora_msg.h"
#include "radio_config.h"

#include "smtc_sw_platform_helper.h"
#include "smtc_modem_hal.h"

// --- CONFIGURAÇÃO DE IDENTIDADE ---
// Placa A: 0x01 | Placa B: 0x02 | Placa C (Xereta): 0x03
#define MY_ID            0x01  // <--- MUDE PARA 0x01, 0x02 OU 0x03
#define DESTINATION_ID   0x02  // <--- ID DO DESTINO (0x00 PARA O XERETA)

static const smtc_rac_scheduling_t ASAP = SMTC_RAC_ASAP_TRANSACTION;
static const smtc_rac_lora_syncword_t SYNC_WORD = LORA_PRIVATE_NETWORK_SYNCWORD;

typedef struct {
    uint8_t radio_access_id;
    smtc_rac_context_t* transaction;
    bool tx_requested;
    uint32_t cycle_count;
    uint8_t payload[APP_MAX_PAYLOAD_SIZE];
} app_lora_msg_ctx_t;

static app_lora_msg_ctx_t app_ctx = {
    .radio_access_id = 0,
    .transaction = NULL,
    .tx_requested = false,
    .cycle_count = 0,
    .payload = {0},
};

static void app_lora_msg_tx(uint8_t dst, const char* text, uint32_t delay_ms);
static void app_lora_msg_rx(void);
static void post_lora_msg_callback(rp_status_t status);

void app_lora_msg_init(void) {
    printk("APP INIT: P2P Endereçado com Modo Xereta (Meu ID: 0x%02X)\r\n", MY_ID);

    app_ctx.radio_access_id = SMTC_SW_PLATFORM(smtc_rac_open_radio(RAC_HIGH_PRIORITY));
    app_ctx.transaction = smtc_rac_get_context(app_ctx.radio_access_id);

    app_ctx.transaction->smtc_rac_data_buffer_setup.tx_payload_buffer = app_ctx.payload;
    app_ctx.transaction->smtc_rac_data_buffer_setup.rx_payload_buffer = app_ctx.payload;
    app_ctx.transaction->smtc_rac_data_buffer_setup.size_of_tx_payload_buffer = sizeof(app_ctx.payload);
    app_ctx.transaction->smtc_rac_data_buffer_setup.size_of_rx_payload_buffer = sizeof(app_ctx.payload);

    app_ctx.transaction->modulation_type = SMTC_RAC_MODULATION_LORA;
    app_ctx.transaction->radio_params.lora.frequency_in_hz = RF_FREQ_IN_HZ;
    app_ctx.transaction->radio_params.lora.tx_power_in_dbm = TX_OUTPUT_POWER_DBM;
    app_ctx.transaction->radio_params.lora.sf = LORA_SPREADING_FACTOR;
    app_ctx.transaction->radio_params.lora.bw = LORA_BANDWIDTH;
    app_ctx.transaction->radio_params.lora.cr = LORA_CODING_RATE;
    app_ctx.transaction->radio_params.lora.preamble_len_in_symb = LORA_PREAMBLE_LENGTH;
    app_ctx.transaction->radio_params.lora.header_type = LORA_PKT_LEN_MODE;
    app_ctx.transaction->radio_params.lora.sync_word = SYNC_WORD;
    app_ctx.transaction->radio_params.lora.max_rx_size = sizeof(app_ctx.payload);

    app_ctx.transaction->scheduler_config.callback_post_radio_transaction = post_lora_msg_callback;

    app_lora_msg_rx();
}

void app_lora_msg_on_button_press(void) {
    app_ctx.cycle_count++;
    app_ctx.tx_requested = true;
    printk("[BOTAO] Agendando PING #%u para 0x%02X...\n", app_ctx.cycle_count, DESTINATION_ID);
}

static void app_lora_msg_tx(uint8_t dst, const char* text, uint32_t delay_ms) {
    memset(app_ctx.payload, 0, sizeof(app_ctx.payload));
    
    // Envelope: [DESTINO] [ORIGEM] [TEXTO...]
    app_ctx.payload[0] = dst;
    app_ctx.payload[1] = MY_ID;
    strncpy((char*)&app_ctx.payload[2], text, sizeof(app_ctx.payload) - 3);

    uint8_t size = strlen((char*)&app_ctx.payload[2]) + 2;
    app_ctx.transaction->radio_params.lora.is_tx = true;
    app_ctx.transaction->radio_params.lora.tx_size = size;

    app_ctx.transaction->scheduler_config.scheduling = ASAP;
    app_ctx.transaction->scheduler_config.start_time_ms = smtc_modem_hal_get_time_in_ms() + delay_ms;
    smtc_rac_submit_radio_transaction(app_ctx.radio_access_id);
}

static void app_lora_msg_rx(void) {
    memset(app_ctx.payload, 0, sizeof(app_ctx.payload));
    app_ctx.transaction->radio_params.lora.is_tx = false;
    app_ctx.transaction->radio_params.lora.rx_timeout_ms = 500;
    app_ctx.transaction->scheduler_config.scheduling = ASAP;
    app_ctx.transaction->scheduler_config.start_time_ms = smtc_modem_hal_get_time_in_ms();
    smtc_rac_submit_radio_transaction(app_ctx.radio_access_id);
}

static void post_lora_msg_callback(rp_status_t status) {
    char temp_msg[32];
    
    if (app_ctx.tx_requested) {
        app_ctx.tx_requested = false;
        snprintf(temp_msg, sizeof(temp_msg), "PING #%u", app_ctx.cycle_count);
        printk("\n>>> ENVIANDO: %s <<<\n", temp_msg);
        app_lora_msg_tx(DESTINATION_ID, temp_msg, 0);
        return;
    }

    if (status == RP_STATUS_RX_PACKET) {
        uint8_t rx_dst = app_ctx.payload[0];
        uint8_t rx_src = app_ctx.payload[1];
        char* msg_content = (char*)&app_ctx.payload[2];

        // --- MODO XERETA (Se o pacote não for para mim) ---
        if (rx_dst != MY_ID) {
            printk("\n----------------------------------");
            printk("\n [XERETA] Pacote Interceptado!");
            printk("\n   De: 0x%02X -> Para: 0x%02X", rx_src, rx_dst);
            printk("\n   Msg: [%s]", msg_content);
            printk("\n----------------------------------\n");
            
            app_lora_msg_rx();
            return;
        }

        // --- MODO NORMAL (Se o pacote for para mim) ---
        printk("\n----------------------------------");
        printk("\nRECEBIDO DE 0x%02X: [%s]", rx_src, msg_content);
        printk("\n----------------------------------\n");

        if (strstr(msg_content, "PING") != NULL) {
            snprintf(temp_msg, sizeof(temp_msg), "PONG %s", &msg_content[5]);
            printk("Respondendo: %s para 0x%02X\n", temp_msg, rx_src);
            app_lora_msg_tx(rx_src, temp_msg, 300);
        } else if (strstr(msg_content, "PONG") != NULL) {
            printk("Sucesso! Resposta confirmada. Aguardando novo botao...\n");
            app_lora_msg_rx();
        } else {
            app_lora_msg_rx();
        }
    } else {
        app_lora_msg_rx();
    }
}