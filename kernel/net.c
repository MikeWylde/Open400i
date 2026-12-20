/*
 * Networking (2026-12-06): a polled driver for the pSeries virtual LAN
 * (the "l-lan" device QEMU models as spapr-vlan) and a minimal IPv4 stack.
 *
 * Driver: the device is found in the flattened device tree (reg, DMA
 * window, MAC address). Its pages are mapped with H_PUT_TCE like the
 * vSCSI ones. H_REGISTER_LOGICAL_LAN takes a buffer-list page, a receive
 * queue (one page of 16-byte entries) and a filter-list page;
 * H_ADD_LOGICAL_LAN_BUFFER hands the device receive buffers (the first 8
 * bytes of each are our handle, the frame follows), and
 * H_SEND_LOGICAL_LAN sends one frame from a transmit page. Each receive
 * queue entry holds a flag byte (valid, and a toggle bit that flips every
 * time the queue wraps), the frame's offset and length, and the handle of
 * the buffer it landed in. net_poll() looks at the queue, and the console
 * calls it whenever it waits for a key; since 2026-12-11 the device's
 * interrupt only ends the console's idle sleep early (kernel/user.c).
 *
 * Host fuzzing (2026-12-11): built with OPEN400I_HOST_TEST, the hypervisor
 * calls, the time base and the barriers come from tests/net_fuzz.c, which
 * includes this file and feeds it frames (make check-net-fuzz).
 *
 * Stack: one interface with a fixed address (10.0.2.15/24, gateway
 * 10.0.2.2: QEMU's user-mode network defaults). ARP (answers requests for
 * our address, keeps a few replies), IPv4 without options or fragments,
 * ICMP echo (answers pings; PING sends them), and UDP, where port 7
 * echoes every datagram back. Unlike IBM i there is no TCP/IP
 * configuration (no CFGTCP, lines, interfaces or routes to set), no DHCP,
 * no IPv6, and no services beyond those listed here.
 */
#include "open400i.h"

#define H_SUCCESS 0L
#define H_PUT_TCE 0x20U
#define H_REGISTER_LOGICAL_LAN 0x114U
#define H_FREE_LOGICAL_LAN 0x118U
#define H_ADD_LOGICAL_LAN_BUFFER 0x11CU
#define H_SEND_LOGICAL_LAN 0x120U

#define PAGE_BYTES 4096U
#define BD_VALID 0x8000000000000000ULL
#define RXQ_VALID 0x40U
#define RXQ_TOGGLE 0x80U
#define RX_BUFFER_BYTES 2048U
#define RX_BUFFERS 8U
#define RX_PAGES (RX_BUFFERS * RX_BUFFER_BYTES / PAGE_BYTES)
#define ARP_ENTRIES 4U

struct lan_device {
    uint64_t unit_address;
    uint64_t dma_base;
    uint64_t dma_size;
    uint32_t liobn;
    uint8_t mac[6];
    int have_mac;
};

static struct lan_device lan;
static int lan_ready;
static volatile uint8_t *buffer_list;
static volatile uint8_t *receive_queue;
static volatile uint8_t *filter_list;
static volatile uint8_t *transmit;
static uintptr_t receive_pages[RX_PAGES];
static uint32_t receive_next;     /* byte offset of the next queue entry */
static uint8_t receive_toggle = RXQ_TOGGLE;

static const uint8_t my_ip[4] = {10, 0, 2, 15};
static const uint8_t gateway_ip[4] = {10, 0, 2, 2};
static uint8_t arp_ip[ARP_ENTRIES][4];
static uint8_t arp_mac[ARP_ENTRIES][6];
static uint32_t arp_next;

static struct net_counts counts;

#ifdef OPEN400I_HOST_TEST
uint64_t net_test_timebase(void);
long net_test_hcall(uint64_t opcode, uint64_t a0, uint64_t a1);
#define NET_SYNC() ((void)0)
#else
#define NET_SYNC() __asm__ volatile("sync" ::: "memory")
#endif

static uint64_t timebase(void)
{
#ifdef OPEN400I_HOST_TEST
    return net_test_timebase();
#else
    uint64_t value;
    __asm__ volatile("mftb %0" : "=r"(value));
    return value;
#endif
}

/* Echo replies seen by PING: the sequence number of the last one. */
static uint32_t ping_reply_sequence;
static int ping_reply_seen;

void net_counts_get(struct net_counts *out)
{
    out->frames_in = counts.frames_in;
    out->frames_out = counts.frames_out;
    out->arp_replies = counts.arp_replies;
    out->pings_answered = counts.pings_answered;
    out->udp_echoed = counts.udp_echoed;
    out->dropped = counts.dropped;
}

/* PAPR hypercall with up to eight arguments (r4-r11); status in r3. */
static long hcall8(uint64_t opcode, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                   uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7)
{
#ifdef OPEN400I_HOST_TEST
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    return net_test_hcall(opcode, a0, a1);
#else
    register uint64_t r3 __asm__("r3") = opcode;
    register uint64_t r4 __asm__("r4") = a0;
    register uint64_t r5 __asm__("r5") = a1;
    register uint64_t r6 __asm__("r6") = a2;
    register uint64_t r7 __asm__("r7") = a3;
    register uint64_t r8 __asm__("r8") = a4;
    register uint64_t r9 __asm__("r9") = a5;
    register uint64_t r10 __asm__("r10") = a6;
    register uint64_t r11 __asm__("r11") = a7;
    __asm__ volatile("sc 1"
                     : "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7),
                       "+r"(r8), "+r"(r9), "+r"(r10), "+r"(r11)
                     :
                     : "memory", "r0", "r12", "cr0", "ctr", "xer", "lr");
    return (long)r3;
#endif
}

static uint32_t be32(const volatile uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t cells(const volatile uint8_t *p, uint32_t count)
{
    uint64_t value = 0;
    for (uint32_t i = 0; i < count; ++i) value = (value << 32) | be32(p + i * 4U);
    return value;
}

static int fdt_name_is(const volatile uint8_t *strings, uint32_t size, uint32_t offset,
                       const char *name)
{
    uint32_t i = 0;
    while (name[i] != '\0') {
        if (offset + i >= size || strings[offset + i] != (uint8_t)name[i]) return 0;
        ++i;
    }
    return offset + i < size && strings[offset + i] == 0;
}

/* Finds the first l-lan@ node and reads its unit address, DMA window and MAC. */
static int find_lan(uintptr_t fdt_address, struct lan_device *info)
{
    const volatile uint8_t *fdt = (const volatile uint8_t *)fdt_address;
    uint32_t total = be32(fdt + 4);
    uint32_t structure_offset = be32(fdt + 8);
    uint32_t strings_offset = be32(fdt + 12);
    uint32_t strings_size = be32(fdt + 32);
    uint32_t structure_size = be32(fdt + 36);
    if (be32(fdt) != 0xD00DFEEDU || structure_offset > total ||
        structure_size > total - structure_offset || strings_offset > total ||
        strings_size > total - strings_offset) return 0;
    const volatile uint8_t *structure = fdt + structure_offset;
    const volatile uint8_t *strings = fdt + strings_offset;
    static const char prefix[] = "l-lan@";
    for (uint32_t name = 4; name + 8U < structure_size; ++name) {
        uint32_t n = 0;
        while (n < sizeof(prefix) - 1U && structure[name + n] == (uint8_t)prefix[n]) ++n;
        if (n != sizeof(prefix) - 1U || be32(structure + name - 4U) != 1U) continue;
        uint32_t end = name;
        while (end < structure_size && structure[end] != 0) ++end;
        uint32_t cursor = (end + 4U) & ~3U;
        while (cursor + 4U <= structure_size) {
            uint32_t token = be32(structure + cursor);
            cursor += 4U;
            if (token == 2U || token == 1U) break;
            if (token == 4U) continue;
            if (token != 3U || cursor + 8U > structure_size) return 0;
            uint32_t length = be32(structure + cursor);
            uint32_t name_offset = be32(structure + cursor + 4U);
            cursor += 8U;
            if (length > structure_size - cursor || name_offset >= strings_size) return 0;
            const volatile uint8_t *value = structure + cursor;
            if (fdt_name_is(strings, strings_size, name_offset, "reg") && length >= 4U) {
                info->unit_address = be32(value);
            } else if (fdt_name_is(strings, strings_size, name_offset, "ibm,my-dma-window") &&
                       length >= 20U) {
                info->liobn = be32(value);
                info->dma_base = cells(value + 4, 2);
                info->dma_size = cells(value + 12, 2);
            } else if (fdt_name_is(strings, strings_size, name_offset, "local-mac-address") &&
                       length >= 6U) {
                /* Six bytes, or eight with the MAC in the last six. */
                uint32_t skip = length >= 8U ? length - 6U : 0U;
                for (uint32_t i = 0; i < 6U; ++i) info->mac[i] = value[skip + i];
                info->have_mac = 1;
            }
            cursor = (cursor + length + 3U) & ~3U;
        }
        return info->unit_address != 0 && info->dma_size != 0 && info->have_mac;
    }
    return 0;
}

/*
 * The interrupt number (first cell of "interrupts") and unit address of
 * the first virtual device whose node name starts with prefix, such as
 * "vty@" (2026-12-11); 0 if there is none.
 */
uint32_t net_fdt_vio_irq(uintptr_t fdt_address, const char *prefix, uint64_t *unit)
{
    const volatile uint8_t *fdt = (const volatile uint8_t *)fdt_address;
    uint32_t total = be32(fdt + 4);
    uint32_t structure_offset = be32(fdt + 8);
    uint32_t strings_offset = be32(fdt + 12);
    uint32_t strings_size = be32(fdt + 32);
    uint32_t structure_size = be32(fdt + 36);
    if (be32(fdt) != 0xD00DFEEDU || structure_offset > total ||
        structure_size > total - structure_offset || strings_offset > total ||
        strings_size > total - strings_offset) return 0;
    const volatile uint8_t *structure = fdt + structure_offset;
    const volatile uint8_t *strings = fdt + strings_offset;
    uint32_t prefix_length = 0;
    while (prefix[prefix_length] != '\0') ++prefix_length;
    for (uint32_t name = 4; name + 8U < structure_size; name += 4U) {
        uint32_t n = 0;
        while (n < prefix_length && structure[name + n] == (uint8_t)prefix[n]) ++n;
        if (n != prefix_length || be32(structure + name - 4U) != 1U) continue;
        uint32_t end = name;
        while (end < structure_size && structure[end] != 0) ++end;
        uint32_t cursor = (end + 4U) & ~3U;
        uint32_t irq = 0;
        *unit = 0;
        while (cursor + 4U <= structure_size) {
            uint32_t token = be32(structure + cursor);
            cursor += 4U;
            if (token == 2U || token == 1U) break;
            if (token == 4U) continue;
            if (token != 3U || cursor + 8U > structure_size) return 0;
            uint32_t length = be32(structure + cursor);
            uint32_t name_offset = be32(structure + cursor + 4U);
            cursor += 8U;
            if (length > structure_size - cursor || name_offset >= strings_size) return 0;
            const volatile uint8_t *value = structure + cursor;
            if (fdt_name_is(strings, strings_size, name_offset, "reg") && length >= 4U)
                *unit = be32(value);
            else if (fdt_name_is(strings, strings_size, name_offset, "interrupts") && length >= 4U)
                irq = be32(value);
            cursor = (cursor + length + 3U) & ~3U;
        }
        return *unit != 0 ? irq : 0;
    }
    return 0;
}

static uint64_t iova(uintptr_t page)
{
    return page - lan.dma_base;
}

static int map_page(uintptr_t page)
{
    if (page < lan.dma_base || page - lan.dma_base > lan.dma_size - PAGE_BYTES) return 0;
    return hcall8(H_PUT_TCE, lan.liobn, iova(page), (page & ~0xFFFULL) | 3U,
                  0, 0, 0, 0, 0) == H_SUCCESS;
}

static volatile uint8_t *new_page(void)
{
    volatile uint8_t *page = (volatile uint8_t *)page_alloc();
    if (page == 0) return 0;
    for (uint32_t i = 0; i < PAGE_BYTES; ++i) page[i] = 0;
    NET_SYNC();
    if (!map_page((uintptr_t)page)) return 0;
    return page;
}

static uint64_t descriptor(uint64_t address, uint32_t length)
{
    return BD_VALID | ((uint64_t)(length & 0xFFFFFFU) << 32) | (address & 0xFFFFFFFFULL);
}

static volatile uint8_t *receive_buffer(uint32_t index)
{
    return (volatile uint8_t *)(receive_pages[index / 2U] + (index % 2U) * RX_BUFFER_BYTES);
}

static int add_buffer(uint32_t index)
{
    volatile uint8_t *buffer = receive_buffer(index);
    /* The handle the device copies into the queue entry. */
    for (uint32_t i = 0; i < 8U; ++i) buffer[i] = 0;
    buffer[7] = (uint8_t)index;
    NET_SYNC();
    return hcall8(H_ADD_LOGICAL_LAN_BUFFER, lan.unit_address,
                  descriptor(iova((uintptr_t)buffer), RX_BUFFER_BYTES), 0, 0, 0, 0, 0, 0) ==
           H_SUCCESS;
}

int net_init(uintptr_t fdt_address)
{
    lan_ready = 0;
    if (!find_lan(fdt_address, &lan)) return 0;
    buffer_list = new_page();
    receive_queue = new_page();
    filter_list = new_page();
    transmit = new_page();
    if (buffer_list == 0 || receive_queue == 0 || filter_list == 0 || transmit == 0) return -1;
    for (uint32_t i = 0; i < RX_PAGES; ++i) {
        volatile uint8_t *page = new_page();
        if (page == 0) return -1;
        receive_pages[i] = (uintptr_t)page;
    }
    uint64_t mac = 0;
    for (uint32_t i = 0; i < 6U; ++i) mac = (mac << 8) | lan.mac[i];
    long rc = hcall8(H_REGISTER_LOGICAL_LAN, lan.unit_address,
                     iova((uintptr_t)buffer_list),
                     descriptor(iova((uintptr_t)receive_queue), PAGE_BYTES),
                     iova((uintptr_t)filter_list), mac, 0, 0, 0);
    if (rc != H_SUCCESS) return -2;
    receive_next = 0;
    receive_toggle = RXQ_TOGGLE;
    for (uint32_t i = 0; i < RX_BUFFERS; ++i)
        if (!add_buffer(i)) return -3;
    lan_ready = 1;
    return 1;
}

int net_ready(void)
{
    return lan_ready;
}

void net_mac(uint8_t out[6])
{
    for (uint32_t i = 0; i < 6U; ++i) out[i] = lan.mac[i];
}

void net_ip(uint8_t out[4])
{
    for (uint32_t i = 0; i < 4U; ++i) out[i] = my_ip[i];
}

/* Sends length bytes of transmit[] (padded to the Ethernet minimum). */
static int send_frame(uint32_t length)
{
    if (length < 60U) {
        for (uint32_t i = length; i < 60U; ++i) transmit[i] = 0;
        length = 60U;
    }
    NET_SYNC();
    long rc = hcall8(H_SEND_LOGICAL_LAN, lan.unit_address,
                     descriptor(iova((uintptr_t)transmit), length), 0, 0, 0, 0, 0, 0);
    if (rc != H_SUCCESS) {
        ++counts.dropped;
        return 0;
    }
    ++counts.frames_out;
    return 1;
}

static uint16_t get16(const volatile uint8_t *p)
{
    return (uint16_t)(((uint32_t)p[0] << 8) | p[1]);
}

static void put16(volatile uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static uint32_t checksum_add(uint32_t sum, const volatile uint8_t *data, uint32_t length)
{
    for (uint32_t i = 0; i + 1U < length; i += 2U) sum += get16(data + i);
    if (length & 1U) sum += (uint32_t)data[length - 1U] << 8;
    return sum;
}

static uint16_t checksum_finish(uint32_t sum)
{
    while (sum >> 16) sum = (sum & 0xFFFFU) + (sum >> 16);
    return (uint16_t)~sum;
}

static int same_ip(const volatile uint8_t *a, const uint8_t *b)
{
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static void arp_remember(const volatile uint8_t *ip, const volatile uint8_t *mac)
{
    uint32_t slot = arp_next;
    for (uint32_t i = 0; i < ARP_ENTRIES; ++i)
        if (same_ip(ip, arp_ip[i])) slot = i;
    if (slot == arp_next) arp_next = (arp_next + 1U) % ARP_ENTRIES;
    for (uint32_t i = 0; i < 4U; ++i) arp_ip[slot][i] = ip[i];
    for (uint32_t i = 0; i < 6U; ++i) arp_mac[slot][i] = mac[i];
}

static int arp_lookup(const uint8_t *ip, uint8_t mac[6])
{
    for (uint32_t i = 0; i < ARP_ENTRIES; ++i) {
        if (!same_ip(ip, arp_ip[i])) continue;
        for (uint32_t n = 0; n < 6U; ++n) mac[n] = arp_mac[i][n];
        return 1;
    }
    return 0;
}

/* Ethernet header in transmit[0..13]. */
static void ethernet_header(const uint8_t *destination, uint32_t type)
{
    for (uint32_t i = 0; i < 6U; ++i) {
        transmit[i] = destination[i];
        transmit[6U + i] = lan.mac[i];
    }
    put16(transmit + 12, type);
}

static void arp_send(uint32_t operation, const uint8_t *target_mac, const uint8_t *target_ip)
{
    static const uint8_t broadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    ethernet_header(operation == 1U ? broadcast : target_mac, 0x0806U);
    volatile uint8_t *arp = transmit + 14;
    put16(arp, 1U);          /* Ethernet */
    put16(arp + 2, 0x0800U); /* IPv4 */
    arp[4] = 6;
    arp[5] = 4;
    put16(arp + 6, operation);
    for (uint32_t i = 0; i < 6U; ++i) {
        arp[8U + i] = lan.mac[i];
        arp[18U + i] = operation == 1U ? 0U : target_mac[i];
    }
    for (uint32_t i = 0; i < 4U; ++i) {
        arp[14U + i] = my_ip[i];
        arp[24U + i] = target_ip[i];
    }
    (void)send_frame(14U + 28U);
}

/* IPv4 header for a datagram of payload bytes to ip/mac; returns where the
 * payload starts in transmit[]. */
static volatile uint8_t *ip_header(const uint8_t *mac, const uint8_t *ip, uint32_t protocol,
                                   uint32_t payload)
{
    static uint32_t identification;
    ethernet_header(mac, 0x0800U);
    volatile uint8_t *header = transmit + 14;
    header[0] = 0x45;
    header[1] = 0;
    put16(header + 2, 20U + payload);
    put16(header + 4, ++identification);
    put16(header + 6, 0x4000U); /* don't fragment */
    header[8] = 64;
    header[9] = (uint8_t)protocol;
    put16(header + 10, 0);
    for (uint32_t i = 0; i < 4U; ++i) {
        header[12U + i] = my_ip[i];
        header[16U + i] = ip[i];
    }
    put16(header + 10, checksum_finish(checksum_add(0, header, 20U)));
    return header + 20;
}

static void handle_arp(const volatile uint8_t *frame, uint32_t length)
{
    if (length < 14U + 28U) return;
    const volatile uint8_t *arp = frame + 14;
    if (get16(arp) != 1U || get16(arp + 2) != 0x0800U || arp[4] != 6U || arp[5] != 4U) return;
    uint32_t operation = get16(arp + 6);
    if (!same_ip(arp + 24, my_ip)) return;
    arp_remember(arp + 14, arp + 8);
    if (operation == 1U) {
        uint8_t mac[6], ip[4];
        for (uint32_t i = 0; i < 6U; ++i) mac[i] = arp[8U + i];
        for (uint32_t i = 0; i < 4U; ++i) ip[i] = arp[14U + i];
        arp_send(2U, mac, ip);
    } else if (operation == 2U) {
        ++counts.arp_replies;
    }
}

/*
 * TCP (2026-12-06): just enough for one remote console connection on port
 * 23 (or a 5250 session on port 5250) and, since 2026-12-10, up to
 * NET_SERVICE_SLOTS connections to the SQL service on port 4400 (see
 * kernel.c, sql_service_poll). Each connection has its own state and
 * buffers (struct tcp_conn); tc is the one being worked on (conns[tci]) and is
 * the console connection outside these functions. Data that arrives out of order is dropped
 * (the peer sends it again); what we send waits in a 4 KiB buffer until it
 * is acknowledged and is sent again, from the first unacknowledged byte,
 * if no acknowledgement comes within 300 ms. No options are sent or read
 * (the peer's MSS is assumed to be at least 1024), there is no congestion
 * control, no urgent data and no TIME-WAIT. Other ports answer with RST.
 */
#define TCP_PORT_TEXT 23U
#define TCP_PORT_5250 5250U   /* 5250 terminal sessions (kernel/tn5250.c) */
#define TCP_PORT_SQL 4400U    /* the SQL service (2026-12-10) */
#define TCP_PORT_SESSION NET_SESSION_PORT /* separate sessions (2026-12-14) */
#define TCP_PORT tcp_local_port
#define TCP_TX_BYTES 4096U
#define TCP_RX_BYTES 1024U
#define TCP_SEGMENT 1024U
#define TCP_FIN 0x01U
#define TCP_SYN 0x02U
#define TCP_RST 0x04U
#define TCP_PSH 0x08U
#define TCP_ACK 0x10U

enum { TCP_LISTEN, TCP_SYN_RECEIVED, TCP_ESTABLISHED, TCP_FIN_SENT, TCP_LAST_ACK };

struct tcp_conn {
    uint32_t state;      /* TCP_LISTEN when free */
    uint32_t local_port; /* the port of the connection */
    uint8_t peer_ip[4];
    uint8_t peer_mac[6];
    uint32_t peer_port;
    uint32_t iss, snd_una, snd_nxt, end, snd_wnd, rcv_nxt;
    uint64_t sent_at;
    uint64_t closing_since;
    uint8_t tx[TCP_TX_BYTES];
    uint8_t rx[TCP_RX_BYTES];
    uint32_t rx_read, rx_write;
    uint32_t telnet_skip; /* bytes of a telnet command still to drop */
    uint8_t last_in;
    int announce;         /* bit 1 connected, bit 2 closed: for the kernel */
};

/* conns[0]: the console's (port 23 or 5250); then the SQL service's; then
 * the separate sessions' (port 2424). */
static struct tcp_conn conns[NET_CONN_COUNT];
/* An index, not a pointer: the kernel moves itself at boot and does not
 * adjust pointers stored in its data (open400i_relocation_delta). */
static uint32_t tci;
#define tc (&conns[tci])
static uint32_t tcp_connections; /* console connections so far */

#define tcp_state (tc->state)
#define tcp_local_port (tc->local_port)
#define tcp_peer_ip (tc->peer_ip)
#define tcp_peer_mac (tc->peer_mac)
#define tcp_peer_port (tc->peer_port)
#define tcp_iss (tc->iss)
#define tcp_snd_una (tc->snd_una)
#define tcp_snd_nxt (tc->snd_nxt)
#define tcp_end (tc->end)
#define tcp_snd_wnd (tc->snd_wnd)
#define tcp_rcv_nxt (tc->rcv_nxt)
#define tcp_sent_at (tc->sent_at)
#define tcp_closing_since (tc->closing_since)
#define tcp_tx (tc->tx)
#define tcp_rx (tc->rx)
#define tcp_rx_read (tc->rx_read)
#define tcp_rx_write (tc->rx_write)
#define tcp_telnet_skip (tc->telnet_skip)
#define tcp_last_in (tc->last_in)
#define tcp_announce (tc->announce)

static int seq_before(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) < 0;
}

static uint32_t tcp_rx_space(void)
{
    return TCP_RX_BYTES - (tcp_rx_write - tcp_rx_read);
}

/* Sends one segment: flags, sequence number, and length bytes of tcp_tx
 * starting at sequence number seq (data only with length != 0). */
static void tcp_send(const uint8_t *mac, const uint8_t *ip, uint32_t local_port,
                     uint32_t remote_port, uint32_t flags, uint32_t seq, uint32_t ack,
                     uint32_t length)
{
    volatile uint8_t *tcp = ip_header(mac, ip, 6U, 20U + length);
    put16(tcp, local_port);
    put16(tcp + 2, remote_port);
    put16(tcp + 4, seq >> 16);
    put16(tcp + 6, seq);
    put16(tcp + 8, ack >> 16);
    put16(tcp + 10, ack);
    tcp[12] = 5U << 4;
    tcp[13] = (uint8_t)flags;
    put16(tcp + 14, tcp_rx_space());
    put16(tcp + 16, 0);
    put16(tcp + 18, 0);
    for (uint32_t i = 0; i < length; ++i)
        tcp[20U + i] = tcp_tx[(seq - tcp_iss - 1U + i) % TCP_TX_BYTES];
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 4U; ++i) {
        sum += (uint32_t)my_ip[i] << (i % 2U ? 0 : 8);
        sum += (uint32_t)ip[i] << (i % 2U ? 0 : 8);
    }
    sum += 6U + 20U + length;
    put16(tcp + 16, checksum_finish(checksum_add(sum, tcp, 20U + length)));
    (void)send_frame(14U + 20U + 20U + length);
}

static void tcp_reply(uint32_t flags)
{
    tcp_send(tcp_peer_mac, tcp_peer_ip, TCP_PORT, tcp_peer_port, flags, tcp_snd_nxt,
             tcp_rcv_nxt, 0);
}

/* Sends what the window allows from tcp_snd_nxt on. */
static void tcp_output(void)
{
    if (tcp_state != TCP_ESTABLISHED) return;
    while (tcp_snd_nxt != tcp_end) {
        uint32_t in_flight = tcp_snd_nxt - tcp_snd_una;
        uint32_t window = tcp_snd_wnd < TCP_TX_BYTES ? tcp_snd_wnd : TCP_TX_BYTES;
        if (in_flight >= window) return;
        uint32_t length = tcp_end - tcp_snd_nxt;
        if (length > window - in_flight) length = window - in_flight;
        if (length > TCP_SEGMENT) length = TCP_SEGMENT;
        tcp_send(tcp_peer_mac, tcp_peer_ip, TCP_PORT, tcp_peer_port, TCP_ACK | TCP_PSH,
                 tcp_snd_nxt, tcp_rcv_nxt, length);
        tcp_snd_nxt += length;
        tcp_sent_at = timebase();
    }
}

static void tcp_reset_connection(void)
{
    if (tcp_state == TCP_ESTABLISHED || tcp_state == TCP_FIN_SENT ||
        tcp_state == TCP_LAST_ACK) tcp_announce |= 2;
    tcp_state = TCP_LISTEN;
    tcp_rx_read = tcp_rx_write = 0;
    tcp_telnet_skip = 0;
}

/* Stores received bytes for the console: drops telnet commands (IAC ...),
 * turns CR LF and CR NUL into CR, and a lone LF into CR. */
static void tcp_store(uint8_t byte)
{
    if (tcp_local_port == TCP_PORT_5250 || tcp_local_port == TCP_PORT_SQL) {
        /* kernel/tn5250.c parses telnet itself; the SQL service reads lines. */
        if (tcp_rx_space() != 0) tcp_rx[tcp_rx_write++ % TCP_RX_BYTES] = byte;
        return;
    }
    if (tcp_telnet_skip != 0) {
        --tcp_telnet_skip;
        return;
    }
    if (byte == 0xFFU) {
        tcp_telnet_skip = 2;
        return;
    }
    if ((byte == '\n' || byte == 0) && tcp_last_in == '\r') {
        tcp_last_in = byte;
        return;
    }
    tcp_last_in = byte;
    if (byte == '\n') byte = '\r';
    if (tcp_rx_space() == 0) return;
    tcp_rx[tcp_rx_write % TCP_RX_BYTES] = byte;
    ++tcp_rx_write;
}

static void handle_tcp(const uint8_t *source_mac, const uint8_t *source_ip,
                       const volatile uint8_t *tcp, uint32_t length)
{
    if (length < 20U) return;
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 4U; ++i) {
        sum += (uint32_t)source_ip[i] << (i % 2U ? 0 : 8);
        sum += (uint32_t)my_ip[i] << (i % 2U ? 0 : 8);
    }
    sum += 6U + length;
    if (checksum_finish(checksum_add(sum, tcp, length)) != 0) {
        ++counts.dropped;
        return;
    }
    uint32_t source_port = get16(tcp), destination_port = get16(tcp + 2);
    uint32_t seq = ((uint32_t)get16(tcp + 4) << 16) | get16(tcp + 6);
    uint32_t ack = ((uint32_t)get16(tcp + 8) << 16) | get16(tcp + 10);
    uint32_t offset = (tcp[12] >> 4) * 4U;
    uint32_t flags = tcp[13];
    if (offset < 20U || offset > length) return;
    const volatile uint8_t *data = tcp + offset;
    uint32_t data_length = length - offset;
    int ours = 0;
    for (uint32_t i = 0; i < NET_CONN_COUNT && !ours; ++i) {
        struct tcp_conn *c = &conns[i];
        if (c->state != TCP_LISTEN && destination_port == c->local_port &&
            source_port == c->peer_port && same_ip(source_ip, c->peer_ip)) {
            tci = i; /* net_poll() puts tci back */
            ours = 1;
        }
    }
    if (!ours) {
        if (flags & TCP_RST) return;
        /* A free connection for the port: the console's, or a service slot. */
        struct tcp_conn *free = 0;
        if ((destination_port == TCP_PORT_TEXT || destination_port == TCP_PORT_5250) &&
            conns[0].state == TCP_LISTEN) free = &conns[0];
        for (uint32_t i = 1; destination_port == TCP_PORT_SQL && free == 0 &&
                             i < 1U + NET_SERVICE_SLOTS; ++i)
            if (conns[i].state == TCP_LISTEN) free = &conns[i];
        for (uint32_t i = 1U + NET_SERVICE_SLOTS; destination_port == TCP_PORT_SESSION &&
                             free == 0 && i < NET_CONN_COUNT; ++i)
            if (conns[i].state == TCP_LISTEN) free = &conns[i];
        if (free != 0 && (flags & (TCP_SYN | TCP_ACK)) == TCP_SYN) {
            tci = (uint32_t)(free - conns);
            tcp_local_port = destination_port;
            for (uint32_t i = 0; i < 4U; ++i) tcp_peer_ip[i] = source_ip[i];
            for (uint32_t i = 0; i < 6U; ++i) tcp_peer_mac[i] = source_mac[i];
            tcp_peer_port = source_port;
            tcp_iss = (uint32_t)timebase() * 2654435761U;
            tcp_snd_una = tcp_iss;
            tcp_snd_nxt = tcp_iss + 1U;
            tcp_end = tcp_iss + 1U;
            tcp_snd_wnd = get16(tcp + 14);
            tcp_rcv_nxt = seq + 1U;
            tcp_rx_read = tcp_rx_write = 0;
            tcp_telnet_skip = 0;
            tcp_last_in = 0;
            tcp_state = TCP_SYN_RECEIVED;
            tcp_closing_since = timebase(); /* the handshake's start */
            tcp_send(tcp_peer_mac, tcp_peer_ip, TCP_PORT, tcp_peer_port, TCP_SYN | TCP_ACK,
                     tcp_iss, tcp_rcv_nxt, 0);
            tcp_sent_at = timebase();
            return;
        }
        /* Anything else: reset it (port closed, or a second connection). */
        uint32_t reply_seq = (flags & TCP_ACK) ? ack : 0;
        uint32_t reply_ack = seq + data_length + ((flags & TCP_SYN) ? 1U : 0U) +
                             ((flags & TCP_FIN) ? 1U : 0U);
        tcp_send(source_mac, source_ip, destination_port, source_port,
                 TCP_RST | ((flags & TCP_ACK) ? 0U : TCP_ACK), reply_seq, reply_ack, 0);
        return;
    }
    if (flags & TCP_RST) {
        tcp_reset_connection();
        return;
    }
    if (flags & TCP_SYN) {
        /* A repeated SYN: answer again while the handshake is open. */
        if (tcp_state == TCP_SYN_RECEIVED)
            tcp_send(tcp_peer_mac, tcp_peer_ip, TCP_PORT, tcp_peer_port, TCP_SYN | TCP_ACK,
                     tcp_iss, tcp_rcv_nxt, 0);
        return;
    }
    if (flags & TCP_ACK) {
        if (!seq_before(tcp_snd_nxt, ack) && seq_before(tcp_snd_una, ack)) {
            tcp_snd_una = ack;
            tcp_sent_at = timebase();
        }
        tcp_snd_wnd = get16(tcp + 14);
        if (tcp_state == TCP_SYN_RECEIVED && ack == tcp_iss + 1U) {
            tcp_state = TCP_ESTABLISHED;
            if (tc == &conns[0]) ++tcp_connections;
            tcp_announce |= 1;
        }
        if ((tcp_state == TCP_FIN_SENT || tcp_state == TCP_LAST_ACK) &&
            tcp_snd_una == tcp_end + 1U) {
            if (tcp_state == TCP_LAST_ACK) {
                tcp_reset_connection();
                return;
            }
        }
    }
    if (tcp_state == TCP_SYN_RECEIVED) return;
    if (data_length != 0) {
        if (seq == tcp_rcv_nxt && data_length <= tcp_rx_space() &&
            tcp_state == TCP_ESTABLISHED) {
            for (uint32_t i = 0; i < data_length; ++i) tcp_store(data[i]);
            tcp_rcv_nxt += data_length;
        }
        tcp_reply(TCP_ACK);
    }
    if ((flags & TCP_FIN) && seq + data_length == tcp_rcv_nxt) {
        tcp_rcv_nxt += 1U;
        if (tcp_state == TCP_ESTABLISHED) {
            /* The peer is done: drop what is unsent and close our side. */
            tcp_end = tcp_snd_nxt;
            tcp_state = TCP_LAST_ACK;
            tcp_closing_since = timebase();
            tcp_reply(TCP_FIN | TCP_ACK);
            tcp_snd_nxt += 1U;
        } else if (tcp_state == TCP_FIN_SENT) {
            tcp_reply(TCP_ACK);
            tcp_reset_connection();
        } else {
            tcp_reply(TCP_ACK);
        }
    }
    tcp_output();
}

/* Retransmits after 300 ms without progress; gives up on a close, or on a
 * handshake the peer never finishes, after 3 s (2026-12-11: before, such a
 * half-open connection kept its slot for good, so a few SYNs from
 * addresses that never answer locked the SQL service and the console). */
static void tcp_timer_one(void);

static void tcp_timer(void)
{
    for (uint32_t i = 0; i < NET_CONN_COUNT; ++i) {
        tci = i;
        tcp_timer_one();
    }
    tci = 0;
}

static void tcp_timer_one(void)
{
    if (tcp_state == TCP_LISTEN) return;
    uint64_t now = timebase();
    if ((tcp_state == TCP_SYN_RECEIVED || tcp_state == TCP_FIN_SENT ||
         tcp_state == TCP_LAST_ACK) &&
        now - tcp_closing_since > 3U * open400i_timebase_hz) {
        tcp_reset_connection();
        return;
    }
    if (tcp_snd_una == tcp_snd_nxt || now - tcp_sent_at < open400i_timebase_hz / 3U) return;
    tcp_sent_at = now;
    if (tcp_state == TCP_SYN_RECEIVED) {
        tcp_send(tcp_peer_mac, tcp_peer_ip, TCP_PORT, tcp_peer_port, TCP_SYN | TCP_ACK,
                 tcp_iss, tcp_rcv_nxt, 0);
    } else if (tcp_state == TCP_ESTABLISHED) {
        tcp_snd_nxt = tcp_snd_una;
        tcp_output();
    } else {
        /* Our FIN is lost or unanswered: send it again. */
        tcp_send(tcp_peer_mac, tcp_peer_ip, TCP_PORT, tcp_peer_port, TCP_FIN | TCP_ACK,
                 tcp_end, tcp_rcv_nxt, 0);
    }
}

int net_remote_connected(void)
{
    return tcp_state == TCP_ESTABLISHED;
}

/* 0 no connection, 1 text console (port 23), 2 5250 session (port 5250). */
int net_remote_mode(void)
{
    if (tcp_state != TCP_ESTABLISHED) return 0;
    return tcp_local_port == TCP_PORT_5250 ? 2 : 1;
}

/* Bit 1: a remote console connected; bit 2: one went away (each once). */
int net_remote_event(uint8_t peer_ip[4])
{
    int event = tcp_announce;
    tcp_announce = 0;
    for (uint32_t i = 0; i < 4U; ++i) peer_ip[i] = tcp_peer_ip[i];
    return event;
}

uint32_t net_remote_connections(void)
{
    return tcp_connections;
}

/* Copies console output to the remote console (LF becomes CR LF). Waits up
 * to 2 s for buffer space, then drops the connection. */
static void tcp_queue(const char *bytes, uint64_t length, int text);

void net_remote_write(const char *bytes, uint64_t length)
{
    if (tcp_state != TCP_ESTABLISHED || tcp_local_port != TCP_PORT_TEXT) return;
    tcp_queue(bytes, length, 1);
}

/* Bytes as they are (5250 sessions). */
void net_remote_send_raw(const char *bytes, uint64_t length)
{
    if (tcp_state != TCP_ESTABLISHED) return;
    tcp_queue(bytes, length, 0);
}

static void tcp_queue(const char *bytes, uint64_t length, int text)
{
    for (uint64_t i = 0; i < length; ++i) {
        uint32_t need = text && bytes[i] == '\n' ? 2U : 1U;
        uint64_t start = timebase();
        while (TCP_TX_BYTES - (tcp_end - tcp_snd_una) < need) {
            net_poll();
            if (tcp_state != TCP_ESTABLISHED) return;
            if (timebase() - start > 2U * open400i_timebase_hz) {
                tcp_send(tcp_peer_mac, tcp_peer_ip, TCP_PORT, tcp_peer_port,
                         TCP_RST | TCP_ACK, tcp_snd_nxt, tcp_rcv_nxt, 0);
                tcp_reset_connection();
                return;
            }
        }
        if (text && bytes[i] == '\n') tcp_tx[(tcp_end++ - tcp_iss - 1U) % TCP_TX_BYTES] = '\r';
        tcp_tx[(tcp_end++ - tcp_iss - 1U) % TCP_TX_BYTES] = (uint8_t)bytes[i];
    }
    tcp_output();
}

/* One byte typed on the remote console, if any (5250: the session's keys). */
int net_remote_read(uint8_t *byte)
{
    if (tcp_state == TCP_ESTABLISHED && tcp_local_port == TCP_PORT_5250)
        return tn5250_input_char(byte);
    return net_remote_recv_raw(byte);
}

/* One received byte as it came. */
int net_remote_recv_raw(uint8_t *byte)
{
    if (tcp_rx_read == tcp_rx_write) return 0;
    *byte = tcp_rx[tcp_rx_read % TCP_RX_BYTES];
    ++tcp_rx_read;
    /* Opening the window again after it was full. */
    if (tcp_state == TCP_ESTABLISHED && tcp_rx_space() == TCP_SEGMENT) tcp_reply(TCP_ACK);
    return 1;
}

/* Closes the remote console from our side (FIN after the buffered output). */
void net_remote_close(void)
{
    if (tcp_state != TCP_ESTABLISHED) return;
    uint64_t start = timebase();
    while (tcp_snd_una != tcp_end && tcp_state == TCP_ESTABLISHED &&
           timebase() - start < 2U * open400i_timebase_hz) net_poll();
    if (tcp_state != TCP_ESTABLISHED) return;
    tcp_snd_nxt = tcp_end;
    tcp_state = TCP_FIN_SENT;
    tcp_closing_since = timebase();
    tcp_reply(TCP_FIN | TCP_ACK);
    tcp_snd_nxt += 1U;
}

/*
 * The SQL service's connections (2026-12-10), slot 0 to
 * NET_SERVICE_SLOTS - 1, and the separate sessions' after them
 * (2026-12-14): the same calls as the remote console's, on that slot's
 * connection. Text written turns LF into CR LF.
 */
static uint32_t service_select(uint32_t slot)
{
    uint32_t saved = tci;
    tci = 1U + slot;
    return saved;
}

#define NET_ALL_SLOTS (NET_SERVICE_SLOTS + NET_SESSION_SLOTS)

int net_service_connected(uint32_t slot)
{
    return slot < NET_ALL_SLOTS && conns[1U + slot].state == TCP_ESTABLISHED;
}

int net_service_event(uint32_t slot, uint8_t peer_ip[4])
{
    if (slot >= NET_ALL_SLOTS) return 0;
    struct tcp_conn *c = &conns[1U + slot];
    int event = c->announce;
    c->announce = 0;
    for (uint32_t i = 0; i < 4U; ++i) peer_ip[i] = c->peer_ip[i];
    return event;
}

void net_service_write(uint32_t slot, const char *bytes, uint64_t length)
{
    if (!net_service_connected(slot)) return;
    uint32_t saved = service_select(slot);
    tcp_queue(bytes, length, 1);
    tci = saved;
}

int net_service_read(uint32_t slot, uint8_t *byte)
{
    if (slot >= NET_ALL_SLOTS) return 0;
    uint32_t saved = service_select(slot);
    int got = net_remote_recv_raw(byte);
    tci = saved;
    return got;
}

/* Received bytes not read yet (2026-12-14). */
uint32_t net_service_pending(uint32_t slot)
{
    if (slot >= NET_ALL_SLOTS) return 0;
    return conns[1U + slot].rx_write - conns[1U + slot].rx_read;
}

void net_service_close(uint32_t slot)
{
    if (!net_service_connected(slot)) return;
    uint32_t saved = service_select(slot);
    net_remote_close();
    tci = saved;
}

static void handle_ipv4(const volatile uint8_t *frame, uint32_t length)
{
    if (length < 14U + 20U) return;
    const volatile uint8_t *header = frame + 14;
    uint32_t header_length = (header[0] & 0x0FU) * 4U;
    uint32_t total = get16(header + 2);
    if ((header[0] >> 4) != 4U || header_length < 20U || total < header_length ||
        14U + total > length || checksum_finish(checksum_add(0, header, header_length)) != 0 ||
        (get16(header + 6) & 0x3FFFU) != 0 || !same_ip(header + 16, my_ip)) {
        ++counts.dropped;
        return;
    }
    uint8_t source_mac[6], source_ip[4];
    for (uint32_t i = 0; i < 6U; ++i) source_mac[i] = frame[6U + i];
    for (uint32_t i = 0; i < 4U; ++i) source_ip[i] = header[12U + i];
    const volatile uint8_t *payload = header + header_length;
    uint32_t payload_length = total - header_length;
    if (header[9] == 1U && payload_length >= 8U) {
        if (checksum_finish(checksum_add(0, payload, payload_length)) != 0) return;
        if (payload[0] == 8U && payload_length <= 1400U) {
            /* Echo request: answer with the same identifier, sequence and data. */
            volatile uint8_t *reply = ip_header(source_mac, source_ip, 1U, payload_length);
            for (uint32_t i = 0; i < payload_length; ++i) reply[i] = payload[i];
            reply[0] = 0;
            put16(reply + 2, 0);
            put16(reply + 2, checksum_finish(checksum_add(0, reply, payload_length)));
            if (send_frame(14U + 20U + payload_length)) ++counts.pings_answered;
        } else if (payload[0] == 0U && get16(payload + 4) == 0x4F34U) {
            ping_reply_sequence = get16(payload + 6);
            ping_reply_seen = 1;
        }
        return;
    }
    if (header[9] == 6U) {
        handle_tcp(source_mac, source_ip, payload, payload_length);
        return;
    }
    if (header[9] == 17U && payload_length >= 8U) {
        uint32_t source_port = get16(payload), destination_port = get16(payload + 2);
        uint32_t udp_length = get16(payload + 4);
        if (udp_length < 8U || udp_length > payload_length) return;
        if (destination_port == 7U && udp_length <= 1400U) {
            volatile uint8_t *reply = ip_header(source_mac, source_ip, 17U, udp_length);
            put16(reply, 7U);
            put16(reply + 2, source_port);
            put16(reply + 4, udp_length);
            put16(reply + 6, 0); /* no checksum (allowed for UDP over IPv4) */
            for (uint32_t i = 8; i < udp_length; ++i) reply[i] = payload[i];
            if (send_frame(14U + 20U + udp_length)) ++counts.udp_echoed;
        }
        return;
    }
}

/* Handles every frame waiting in the receive queue. */
static void net_poll_frames(void);

void net_poll(void)
{
    if (!lan_ready) return;
    uint32_t saved = tci;
    net_poll_frames();
    tci = saved;
}

static void net_poll_frames(void)
{
    tcp_timer();
    for (uint32_t handled = 0; handled < RX_BUFFERS; ++handled) {
        volatile uint8_t *entry = receive_queue + receive_next;
        NET_SYNC();
        uint8_t flags = entry[0];
        if ((flags & RXQ_VALID) == 0 || (flags & RXQ_TOGGLE) != receive_toggle) return;
        uint32_t offset = get16(entry + 2);
        uint32_t length = be32(entry + 4);
        uint32_t index = entry[15];
        receive_next += 16U;
        if (receive_next >= PAGE_BYTES) {
            receive_next = 0;
            receive_toggle ^= RXQ_TOGGLE;
        }
        if (index >= RX_BUFFERS) {
            ++counts.dropped;
            continue;
        }
        ++counts.frames_in;
        const volatile uint8_t *frame = receive_buffer(index) + offset;
        if (length >= 14U && length <= RX_BUFFER_BYTES && offset <= RX_BUFFER_BYTES - length) {
            uint32_t type = get16(frame + 12);
            if (type == 0x0806U) handle_arp(frame, length);
            else if (type == 0x0800U) handle_ipv4(frame, length);
        }
        (void)add_buffer(index);
    }
}

/* Resolves ip's MAC (the gateway's for other networks), waiting up to
 * about a second; 1 if found. */
static int resolve(const uint8_t *ip, uint8_t mac[6])
{
    const uint8_t *next_hop = ip[0] == my_ip[0] && ip[1] == my_ip[1] && ip[2] == my_ip[2]
        ? ip : gateway_ip;
    if (arp_lookup(next_hop, mac)) return 1;
    for (uint32_t attempt = 0; attempt < 3U; ++attempt) {
        arp_send(1U, 0, next_hop);
        uint64_t start = timebase();
        while (timebase() - start < open400i_timebase_hz / 3U) {
            net_poll();
            if (arp_lookup(next_hop, mac)) return 1;
        }
    }
    return 0;
}

/*
 * Sends one echo request (identifier "O4", sequence) and waits up to a
 * second for its reply. Returns the round trip in microseconds, -1 if the
 * address could not be resolved, -2 if no reply came.
 */
int64_t net_ping(const uint8_t ip[4], uint32_t sequence)
{
    if (!lan_ready) return -3;
    uint8_t mac[6];
    if (!resolve(ip, mac)) return -1;
    volatile uint8_t *icmp = ip_header(mac, ip, 1U, 8U + 32U);
    icmp[0] = 8;
    icmp[1] = 0;
    put16(icmp + 2, 0);
    put16(icmp + 4, 0x4F34U);
    put16(icmp + 6, sequence);
    for (uint32_t i = 0; i < 32U; ++i) icmp[8U + i] = (uint8_t)('a' + i % 26U);
    put16(icmp + 2, checksum_finish(checksum_add(0, icmp, 40U)));
    ping_reply_seen = 0;
    uint64_t start = timebase();
    if (!send_frame(14U + 20U + 40U)) return -2;
    while (timebase() - start < open400i_timebase_hz) {
        net_poll();
        if (ping_reply_seen && ping_reply_sequence == (sequence & 0xFFFFU))
            return (int64_t)((timebase() - start) * 1000000U / open400i_timebase_hz);
    }
    return -2;
}

void net_close(void)
{
    if (lan_ready) {
        (void)hcall8(H_FREE_LOGICAL_LAN, lan.unit_address, 0, 0, 0, 0, 0, 0, 0);
        lan_ready = 0;
    }
}
