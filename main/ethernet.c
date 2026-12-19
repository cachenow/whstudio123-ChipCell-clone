// SPDX-License-Identifier: GPL-3.0-or-later
#include "ethernet.h"
#include "sdkconfig.h"
#ifdef CONFIG_CHIPCELL_ETHERNET
#include <stdio.h>
#include "esp_check.h"
#include "esp_cpu.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "cpu_cycles.h"

#define TAG "chipcell.eth"

// The S31 ROM delay calibration lives above bank B. While RF owns that
// bank a 100 us MDIO wait can read invalid ticks. Only esp_eth is built
// with this replacement. Do not redirect timing in the rest of ESP-IDF.
void chipcell_eth_delay_us(uint32_t us)
{
    uint32_t start = esp_cpu_get_cycle_count();
    while ((uint32_t)(esp_cpu_get_cycle_count() - start) < S31_CPU_US(us)) {
    }
}

static esp_err_t read_reg(esp_eth_handle_t eth, uint32_t addr, uint32_t *value)
{
    esp_eth_phy_reg_rw_data_t reg = {.reg_addr = addr, .reg_value_p = value};
    return esp_eth_ioctl(eth, ETH_CMD_READ_PHY_REG, &reg);
}

static esp_err_t write_reg(esp_eth_handle_t eth, uint32_t addr, uint32_t value)
{
    esp_eth_phy_reg_rw_data_t reg = {.reg_addr = addr, .reg_value_p = &value};
    return esp_eth_ioctl(eth, ETH_CMD_WRITE_PHY_REG, &reg);
}

static esp_err_t tune_yt8531(esp_eth_handle_t eth)
{
    uint32_t high, low, value;
    ESP_RETURN_ON_ERROR(read_reg(eth, 2, &high), TAG, "PHY ID1");
    ESP_RETURN_ON_ERROR(read_reg(eth, 3, &low), TAG, "PHY ID2");
    ESP_RETURN_ON_FALSE(high == 0x4f51 && low == 0xe91b, ESP_ERR_NOT_SUPPORTED, TAG,
                        "Expected YT8531, got %04lx:%04lx", (unsigned long)high, (unsigned long)low);
    // RGMII clock delays for the S31 Function-CoreBoard-1 routing.
    ESP_RETURN_ON_ERROR(write_reg(eth, 0x1e, 0xa001), TAG, "select chip config");
    ESP_RETURN_ON_ERROR(read_reg(eth, 0x1f, &value), TAG, "read chip config");
    ESP_RETURN_ON_ERROR(write_reg(eth, 0x1f, value | (1u << 8)), TAG, "write chip config");
    ESP_RETURN_ON_ERROR(write_reg(eth, 0x1e, 0xa003), TAG, "select RGMII");
    ESP_RETURN_ON_ERROR(read_reg(eth, 0x1f, &value), TAG, "read RGMII");
    return write_reg(eth, 0x1f, (value & ~0xffu) | 0xdd);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT) {
        const ip_event_got_ip_t *event = data;
        const esp_netif_ip_info_t *ip = &event->ip_info;
        printf("ETH ipv4=" IPSTR " gateway=" IPSTR "\n", IP2STR(&ip->ip), IP2STR(&ip->gw));
    } else if (id == ETHERNET_EVENT_CONNECTED) {
        esp_eth_handle_t eth = *(esp_eth_handle_t *)data;
        eth_speed_t speed;
        eth_duplex_t duplex;
        if (esp_eth_ioctl(eth, ETH_CMD_G_SPEED, &speed) == ESP_OK &&
            esp_eth_ioctl(eth, ETH_CMD_G_DUPLEX_MODE, &duplex) == ESP_OK) {
            printf("ETH link=up mbps=%d duplex=%s\n",
                   speed == ETH_SPEED_1000M  ? 1000
                   : speed == ETH_SPEED_100M ? 100
                                             : 10,
                   duplex == ETH_DUPLEX_FULL ? "full" : "half");
        }
    } else if (id == ETHERNET_EVENT_DISCONNECTED) {
        puts("ETH link=down");
    }
}

esp_err_t ethernet_start(void)
{
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");
    eth_mac_config_t mc = ETH_MAC_DEFAULT_CONFIG();
    mc.flags |= ETH_MAC_FLAG_PIN_TO_CORE;
    mc.rx_task_prio = 5; // Below the PBCH renderer on core 0.
    eth_esp32_emac_config_t ec = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    eth_phy_config_t pc = ETH_PHY_DEFAULT_CONFIG();
    pc.reset_gpio_num = 7;
    pc.phy_addr = -1;
    pc.autonego_timeout_ms = 500; // The link timer handles a late cable or slower negotiation.
    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&ec, &mc);
    esp_eth_phy_t *phy = esp_eth_phy_new_generic(&pc);
    esp_eth_handle_t eth = NULL;
    esp_netif_t *netif = NULL;
    esp_eth_netif_glue_handle_t glue = NULL;
    esp_err_t ret = ESP_ERR_NO_MEM;
    if (!mac || !phy)
        goto fail;
    esp_eth_config_t config = ETH_DEFAULT_CONFIG(mac, phy);
    ESP_GOTO_ON_ERROR(esp_eth_driver_install(&config, &eth), fail, TAG, "driver");
    bool negotiate = true;
    ESP_GOTO_ON_ERROR(esp_eth_ioctl(eth, ETH_CMD_S_AUTONEGO, &negotiate), fail, TAG, "autoneg");
    ESP_GOTO_ON_ERROR(tune_yt8531(eth), fail, TAG, "PHY setup");
    esp_netif_config_t ip = ESP_NETIF_DEFAULT_ETH();
    netif = esp_netif_new(&ip);
    ESP_GOTO_ON_FALSE(netif, ESP_ERR_NO_MEM, fail, TAG, "netif allocation");
    glue = esp_eth_new_netif_glue(eth);
    ESP_GOTO_ON_FALSE(glue, ESP_ERR_NO_MEM, fail, TAG, "glue");
    ESP_GOTO_ON_ERROR(esp_netif_attach(netif, glue), fail, TAG, "attach");
    ESP_GOTO_ON_ERROR(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, on_event, NULL), fail, TAG,
                      "link handler");
    ESP_GOTO_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_event, NULL), fail, TAG,
                      "DHCP handler");
    // After start, queued link events can already reference the interface.
    // Keep it alive for the rest of this boot, even if link startup failed.
    return esp_eth_start(eth);
fail:
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_event);
    esp_event_handler_unregister(ETH_EVENT, ESP_EVENT_ANY_ID, on_event);
    if (glue)
        esp_eth_del_netif_glue(glue);
    if (netif)
        esp_netif_destroy(netif);
    if (eth && esp_eth_driver_uninstall(eth) != ESP_OK)
        return ret;
    if (phy)
        phy->del(phy);
    if (mac)
        mac->del(mac);
    return ret;
}
#endif
