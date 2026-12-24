/* ViewKiln ESP-IDF Wi-Fi TCP Custom Transport Implementation (Zero Globals) */
#include "vk_esp32_wifi_transport.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include "esp_log.h"

static const char *TAG = "vk_wifi_tr";

static int wifi_tr_read(void *self, uint8_t *buf, size_t max_len, uint32_t timeout_ms)
{
    vk_esp32_wifi_transport_t *tr = (vk_esp32_wifi_transport_t *)self;
    if (tr == NULL || tr->listen_fd < 0 || buf == NULL || max_len == 0u) return 0;

    struct timeval tv;
    tv.tv_sec = (long)(timeout_ms / 1000u);
    tv.tv_usec = (long)((timeout_ms % 1000u) * 1000u);

    fd_set rfds;
    FD_ZERO(&rfds);
    int maxfd = tr->listen_fd;
    FD_SET(tr->listen_fd, &rfds);
    if (tr->udp_fd >= 0) {
        FD_SET(tr->udp_fd, &rfds);
        if (tr->udp_fd > maxfd) maxfd = tr->udp_fd;
    }
    if (tr->client_fd >= 0) {
        FD_SET(tr->client_fd, &rfds);
        if (tr->client_fd > maxfd) maxfd = tr->client_fd;
    }

    int ready = select(maxfd + 1, &rfds, NULL, NULL, &tv);
    if (ready <= 0) return 0;

    /* Answer zero-config LAN UDP discovery probes ("VK_DISCOVER") */
    if (tr->udp_fd >= 0 && FD_ISSET(tr->udp_fd, &rfds)) {
        uint8_t probe[64];
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        int n = recvfrom(tr->udp_fd, probe, sizeof(probe) - 1u, 0,
                         (struct sockaddr *)&peer, &plen);
        if (n >= 11 && memcmp(probe, "VK_DISCOVER", 11u) == 0) {
            char reply[128];
            int rlen = snprintf(
                reply, sizeof(reply),
                "{\"protocol\":\"VKDP1\",\"port\":%u,\"chip\":\"esp32s3\",\"transport\":\"wifi\"}\n",
                (unsigned)tr->port);
            if (rlen > 0) {
                (void)sendto(tr->udp_fd, reply, (size_t)rlen, 0,
                             (const struct sockaddr *)&peer, plen);
            }
        }
    }

    /* Accept new host connection (replaces stale client if any) */
    if (FD_ISSET(tr->listen_fd, &rfds)) {
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        int cfd = accept(tr->listen_fd, (struct sockaddr *)&peer, &plen);
        if (cfd >= 0) {
            if (tr->client_fd >= 0) close(tr->client_fd);
            tr->client_fd = cfd;
            ESP_LOGI(TAG, "Wireless ViewKiln host connected (fd=%d)", cfd);
        }
    }

    if (tr->client_fd >= 0 && FD_ISSET(tr->client_fd, &rfds)) {
        int n = recv(tr->client_fd, buf, max_len, 0);
        if (n <= 0) {
            close(tr->client_fd);
            tr->client_fd = -1;
            return 0;
        }
        return n;
    }
    return 0;
}

static void wifi_tr_write(void *self, const uint8_t *buf, size_t len)
{
    vk_esp32_wifi_transport_t *tr = (vk_esp32_wifi_transport_t *)self;
    if (tr == NULL || tr->client_fd < 0 || buf == NULL || len == 0u) return;
    size_t sent = 0u;
    while (sent < len) {
        int n = send(tr->client_fd, buf + sent, len - sent, 0);
        if (n <= 0) {
            close(tr->client_fd);
            tr->client_fd = -1;
            break;
        }
        sent += (size_t)n;
    }
}

static const vk_esp32_transport_ops_t s_wifi_ops = {
    .read  = wifi_tr_read,
    .write = wifi_tr_write,
};

const vk_esp32_transport_ops_t *vk_esp32_wifi_transport_ops(void)
{
    return &s_wifi_ops;
}

esp_err_t vk_esp32_wifi_transport_init(vk_esp32_wifi_transport_t *tr, uint16_t tcp_port)
{
    if (tr == NULL) return ESP_ERR_INVALID_ARG;
    tr->listen_fd = -1;
    tr->client_fd = -1;
    tr->udp_fd = -1;
    tr->port = tcp_port > 0u ? tcp_port : VK_ESP32_WIFI_DEFAULT_PORT;

    int lfd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (lfd < 0) return ESP_FAIL;

    int opt = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(tr->port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(lfd, 2) != 0) {
        close(lfd);
        return ESP_FAIL;
    }

    tr->listen_fd = lfd;

    /* Best-effort UDP LAN discovery responder (shares the same select() loop, zero extra tasks) */
    int ufd = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (ufd >= 0) {
        setsockopt(ufd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        struct sockaddr_in uaddr;
        memset(&uaddr, 0, sizeof(uaddr));
        uaddr.sin_family = AF_INET;
        uaddr.sin_port = htons(VK_ESP32_WIFI_DISCOVERY_PORT);
        uaddr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(ufd, (struct sockaddr *)&uaddr, sizeof(uaddr)) == 0) {
            tr->udp_fd = ufd;
        } else {
            close(ufd);
            ESP_LOGW(TAG, "UDP discovery port %u busy; TCP transport still active",
                     (unsigned)VK_ESP32_WIFI_DISCOVERY_PORT);
        }
    }

    ESP_LOGI(TAG, "Wireless VKDP1 TCP transport listening on port %u (UDP discovery %s)",
             (unsigned)tr->port, tr->udp_fd >= 0 ? "enabled" : "disabled");
    return ESP_OK;
}

void vk_esp32_wifi_transport_deinit(vk_esp32_wifi_transport_t *tr)
{
    if (tr == NULL) return;
    if (tr->client_fd >= 0) {
        close(tr->client_fd);
        tr->client_fd = -1;
    }
    if (tr->listen_fd >= 0) {
        close(tr->listen_fd);
        tr->listen_fd = -1;
    }
    if (tr->udp_fd >= 0) {
        close(tr->udp_fd);
        tr->udp_fd = -1;
    }
}
