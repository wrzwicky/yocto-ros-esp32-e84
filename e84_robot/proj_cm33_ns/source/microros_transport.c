#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "cy_secure_sockets.h"
#include <uxr/client/transport.h>
#include <rmw_microros/rmw_microros.h>

/* a.b.c.d -> bytes a,b,c,d in memory on little-endian (network order).
 * VERIFY against the cy_socket_ip_address_t docs / the Infineon UDP example. */
#define MAKE_IPV4(a,b,c,d) ((((uint32_t)(d))<<24)|(((uint32_t)(c))<<16)|(((uint32_t)(b))<<8)|((uint32_t)(a)))

#define LOCAL_UDP_PORT 9999

static cy_socket_t g_sock = CY_SOCKET_INVALID_HANDLE;
static cy_socket_sockaddr_t g_agent;

volatile uint32_t g_tx_pkts, g_tx_bytes, g_rx_pkts, g_rx_bytes, g_rx_max, g_rx_err; //WRZ

static bool udp_open(struct uxrCustomTransport *t)
{
    (void)t;
    if (cy_socket_create(CY_SOCKET_DOMAIN_AF_INET, CY_SOCKET_TYPE_DGRAM,
                         CY_SOCKET_IPPROTO_UDP, &g_sock) != CY_RSLT_SUCCESS) {
        return false;
    }
    /* Explicit bind so recvfrom works; if it fails we continue and rely on
     * the stack's implicit bind on first send. */
    cy_socket_sockaddr_t local;
    memset(&local, 0, sizeof(local));
    local.ip_address.version = CY_SOCKET_IP_VER_V4;
    local.ip_address.ip.v4 = 0;
    local.port = LOCAL_UDP_PORT;
    (void)cy_socket_bind(g_sock, &local, sizeof(local));
    return true;
}

static bool udp_close(struct uxrCustomTransport *t)
{
    (void)t;
    if (g_sock != CY_SOCKET_INVALID_HANDLE) {
        cy_socket_delete(g_sock);
        g_sock = CY_SOCKET_INVALID_HANDLE;
    }
    return true;
}

static size_t udp_write(struct uxrCustomTransport *t, const uint8_t *buf,
                        size_t len, uint8_t *err)
{
    (void)t;
    uint32_t sent = 0;
    cy_rslt_t r = cy_socket_sendto(g_sock, buf, (uint32_t)len, 0,
                                   &g_agent, sizeof(g_agent), &sent);
    if (r != CY_RSLT_SUCCESS) { *err = 1; return 0; }
    g_tx_pkts++; g_tx_bytes += sent; //WRZ
    return sent;
}

static size_t udp_read(struct uxrCustomTransport *t, uint8_t *buf,
                       size_t len, int timeout, uint8_t *err)
{
    (void)t;
    uint32_t to_ms = (timeout > 0) ? (uint32_t)timeout : 1u;  /* 0 might mean "forever" */
    cy_socket_setsockopt(g_sock, CY_SOCKET_SOL_SOCKET, CY_SOCKET_SO_RCVTIMEO,
                         &to_ms, sizeof(to_ms));

    cy_socket_sockaddr_t from;
    uint32_t from_len = sizeof(from);
    uint32_t got = 0;
    cy_rslt_t r = cy_socket_recvfrom(g_sock, buf, (uint32_t)len, 0,
                                     &from, &from_len, &got);
    if (r == CY_RSLT_SUCCESS) {
        g_rx_pkts++; g_rx_bytes += got; if (got > g_rx_max) { g_rx_max = got; } //WRZ
        return got;
    }
    if (r != CY_RSLT_MODULE_SECURE_SOCKETS_TIMEOUT) { 
        *err = 1;
        g_rx_err++; //WRZ
    }
    return 0;   /* timeout is not an error */
}

/* Call once, after Wi-Fi has an IP and cy_socket_init() has run. */
void microros_transport_init(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port)
{
    memset(&g_agent, 0, sizeof(g_agent));
    g_agent.ip_address.version = CY_SOCKET_IP_VER_V4;
    g_agent.ip_address.ip.v4   = MAKE_IPV4(a, b, c, d);
    g_agent.port = port;

    rmw_uros_set_custom_transport(false /* no framing: UDP is packet-based */,
                                  NULL, udp_open, udp_close, udp_write, udp_read);
}
