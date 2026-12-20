/*
 * Host fuzz test of the network stack (2026-12-11): kernel/net.c is
 * built here with OPEN400I_HOST_TEST, so its hypervisor calls, time base
 * and barriers come from this file. A seeded generator plays up to four
 * peers that send ARP, ICMP, UDP and TCP frames, some of them correct
 * (handshakes, data in order, FIN, RST, with the sequence numbers the
 * stack expects) and some damaged or random; the kernel side writes,
 * reads and closes connections in between, and time moves on so
 * retransmissions and close timeouts happen. After every step the test
 * checks the connections' counters and every frame the stack sent
 * (length, IPv4 and TCP checksums). Built with the address and
 * undefined-behaviour sanitizers when the host compiler has them, so a
 * read or write out of bounds stops the run. Usage: net-fuzz-test
 * [steps] [seed]; it prints the counts and "net fuzz OK".
 */
#define OPEN400I_HOST_TEST 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../kernel/net.c"

uint64_t open400i_timebase_hz = 512000000ULL;

void *page_alloc(void)
{
    void *page = aligned_alloc(4096, 4096);
    if (page == NULL) abort();
    return page;
}

/* kernel/tn5250.c is not part of this test: 5250 sessions read raw bytes. */
int tn5250_input_char(uint8_t *byte)
{
    return net_remote_recv_raw(byte);
}

static uint64_t now = 1000000;
static uint64_t rng = 0x9E3779B97F4A7C15ULL;

static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)(rng >> 16);
}

static uint32_t below(uint32_t n)
{
    return n == 0 ? 0 : rnd() % n;
}

uint64_t net_test_timebase(void)
{
    now += open400i_timebase_hz / 2000U; /* every look at the clock: 0.5 ms */
    return now;
}

static void fail(const char *what)
{
    fprintf(stderr, "net fuzz FAILED: %s (rng state %016llx)\n", what,
            (unsigned long long)rng);
    exit(1);
}

/* The peers the generator plays: what each knows of its connection. */
struct peer {
    uint8_t ip[4];
    uint8_t mac[6];
    uint32_t port;       /* its own port */
    uint32_t to_port;    /* ours */
    uint32_t seq;        /* its next sequence number (what we acknowledged) */
    uint32_t ack;        /* what it should acknowledge of ours */
    int synced;          /* it saw our SYN-ACK */
};
static struct peer peers[4];
static uint64_t sent_frames, sent_tcp, sent_bytes;

static uint32_t sum16(const volatile uint8_t *p, uint32_t n, uint32_t sum)
{
    return checksum_add(sum, p, n);
}

/* Every frame the stack sends passes through here. */
static void check_sent(uint32_t length)
{
    ++sent_frames;
    sent_bytes += length;
    if (length < 60U || length > 1514U) fail("frame length out of range");
    uint32_t type = get16(transmit + 12);
    if (type == 0x0806U) return;
    if (type != 0x0800U) fail("unknown frame type sent");
    const volatile uint8_t *ip = transmit + 14;
    if (checksum_finish(sum16(ip, 20U, 0)) != 0) fail("bad IPv4 header checksum sent");
    uint32_t total = get16(ip + 2);
    if (total < 20U || 14U + total > length) fail("IPv4 length longer than the frame");
    if (ip[9] != 6U) return;
    ++sent_tcp;
    const volatile uint8_t *tcp = ip + 20;
    uint32_t tcp_length = total - 20U;
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 4U; ++i) {
        sum += (uint32_t)ip[12U + i] << (i % 2U ? 0 : 8);
        sum += (uint32_t)ip[16U + i] << (i % 2U ? 0 : 8);
    }
    sum += 6U + tcp_length;
    if (checksum_finish(sum16(tcp, tcp_length, sum)) != 0) fail("bad TCP checksum sent");
    if (tcp_length > 20U + TCP_SEGMENT) fail("TCP segment too long");
    /* Teach the matching peer what to send next. */
    for (uint32_t p = 0; p < 4U; ++p) {
        struct peer *peer = &peers[p];
        if (memcmp((const void *)(ip + 16), peer->ip, 4) != 0 || get16(tcp + 2) != peer->port ||
            get16(tcp) != peer->to_port) continue;
        uint32_t seq = ((uint32_t)get16(tcp + 4) << 16) | get16(tcp + 6);
        uint32_t ack = ((uint32_t)get16(tcp + 8) << 16) | get16(tcp + 10);
        uint32_t flags = tcp[13];
        if (flags & TCP_RST) {
            peer->synced = 0;
            break;
        }
        uint32_t end = seq + (tcp_length - 20U) + ((flags & (TCP_SYN | TCP_FIN)) ? 1U : 0U);
        if ((flags & TCP_SYN) || (int32_t)(end - peer->ack) > 0) peer->ack = end;
        if (flags & TCP_SYN) peer->synced = 1;
        if (flags & TCP_ACK) peer->seq = ack;
        break;
    }
}

long net_test_hcall(uint64_t opcode, uint64_t a0, uint64_t a1)
{
    (void)a0;
    if (opcode == H_SEND_LOGICAL_LAN) {
        uint32_t length = (uint32_t)(a1 >> 32) & 0xFFFFFFU;
        if ((a1 & 0xFFFFFFFFULL) != (iova((uintptr_t)transmit) & 0xFFFFFFFFULL))
            fail("frame sent from somewhere other than the transmit page");
        check_sent(length);
        return below(50) == 0 ? 1 : H_SUCCESS; /* sometimes the send fails */
    }
    return H_SUCCESS;
}

static const uint8_t our_mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};

/* Frames being built: up to 1600 bytes, put in a receive buffer later. */
static uint8_t frame[2048];

static uint32_t build_ip(const struct peer *peer, uint32_t protocol, uint32_t payload)
{
    memcpy(frame, our_mac, 6);
    memcpy(frame + 6, peer->mac, 6);
    put16(frame + 12, 0x0800U);
    uint8_t *ip = frame + 14;
    ip[0] = 0x45;
    ip[1] = 0;
    put16(ip + 2, 20U + payload);
    put16(ip + 4, rnd());
    put16(ip + 6, below(8) == 0 ? 0x4000U : 0U);
    ip[8] = 64;
    ip[9] = (uint8_t)protocol;
    put16(ip + 10, 0);
    memcpy(ip + 12, peer->ip, 4);
    memcpy(ip + 16, my_ip, 4);
    put16(ip + 10, checksum_finish(checksum_add(0, ip, 20U)));
    return 14U + 20U + payload;
}

static uint32_t build_tcp(const struct peer *peer, uint32_t flags, uint32_t seq, uint32_t ack,
                          uint32_t data_length)
{
    uint8_t *tcp = frame + 34;
    put16(tcp, peer->port);
    put16(tcp + 2, peer->to_port);
    put16(tcp + 4, seq >> 16);
    put16(tcp + 6, seq);
    put16(tcp + 8, ack >> 16);
    put16(tcp + 10, ack);
    tcp[12] = 5U << 4;
    tcp[13] = (uint8_t)flags;
    put16(tcp + 14, below(6) == 0 ? below(64) : 8192U + below(30000));
    put16(tcp + 16, 0);
    put16(tcp + 18, 0);
    for (uint32_t i = 0; i < data_length; ++i) {
        uint32_t r = below(10);
        tcp[20U + i] = r == 0 ? 0xFFU : r == 1 ? '\r' : r == 2 ? '\n' : r == 3 ? 0 : (uint8_t)rnd();
    }
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 4U; ++i) {
        sum += (uint32_t)peer->ip[i] << (i % 2U ? 0 : 8);
        sum += (uint32_t)my_ip[i] << (i % 2U ? 0 : 8);
    }
    sum += 6U + 20U + data_length;
    put16(tcp + 16, checksum_finish(checksum_add(sum, tcp, 20U + data_length)));
    return build_ip(peer, 6U, 20U + data_length);
}

static uint32_t make_frame(void)
{
    struct peer *peer = &peers[below(4)];
    uint32_t kind = below(100);
    /* Mostly a peer whose handshake is under way, so connections get far. */
    if (kind >= 32 && kind < 79 && below(4) != 0)
        for (uint32_t p = 0, start = below(4); p < 4U; ++p)
            if (peers[(start + p) % 4U].synced) {
                peer = &peers[(start + p) % 4U];
                break;
            }
    if (kind < 8) { /* ARP request or reply, sometimes for another address */
        memset(frame, 0xFF, 6);
        memcpy(frame + 6, peer->mac, 6);
        put16(frame + 12, 0x0806U);
        uint8_t *arp = frame + 14;
        put16(arp, 1U);
        put16(arp + 2, 0x0800U);
        arp[4] = 6;
        arp[5] = 4;
        put16(arp + 6, 1U + below(3));
        memcpy(arp + 8, peer->mac, 6);
        memcpy(arp + 14, peer->ip, 4);
        memset(arp + 18, 0, 6);
        memcpy(arp + 24, my_ip, 4);
        if (below(4) == 0) arp[27] ^= 1;
        return 14U + 28U + below(30);
    }
    if (kind < 16) { /* ICMP echo request, reply or other */
        uint32_t payload = 8U + below(1500);
        uint8_t *icmp = frame + 34;
        for (uint32_t i = 0; i < payload; ++i) icmp[i] = (uint8_t)rnd();
        icmp[0] = below(2) ? 8U : (uint8_t)below(20);
        icmp[1] = 0;
        put16(icmp + 2, 0);
        put16(icmp + 2, checksum_finish(checksum_add(0, icmp, payload)));
        return build_ip(peer, 1U, payload);
    }
    if (kind < 24) { /* UDP, often to the echo port */
        uint32_t payload = 8U + below(1500);
        uint8_t *udp = frame + 34;
        for (uint32_t i = 0; i < payload; ++i) udp[i] = (uint8_t)rnd();
        put16(udp, 1000U + below(100));
        put16(udp + 2, below(2) ? 7U : below(65536));
        put16(udp + 4, below(5) == 0 ? below(65536) : payload - below(8));
        return build_ip(peer, 17U, payload);
    }
    if (kind < 32) { /* SYN to a new connection */
        static const uint32_t ports[] = {23U, 5250U, 4400U, 4400U, 4400U, 80U, 2424U, 2424U};
        peer->port = 1024U + below(60000);
        peer->to_port = ports[below(8)];
        peer->seq = rnd();
        peer->synced = 0;
        uint32_t f = build_tcp(peer, TCP_SYN, peer->seq, 0, 0);
        peer->seq += 1U;
        return f;
    }
    if (kind < 70) { /* in order: ACK and data, as a real peer would */
        uint32_t data = below(3) == 0 ? 0 : 1U + below(below(4) == 0 ? 1400 : 40);
        uint32_t flags = TCP_ACK | (data ? TCP_PSH : 0U);
        uint32_t f = build_tcp(peer, flags, peer->seq, peer->ack, data);
        return f;
    }
    if (kind < 76) { /* FIN */
        uint32_t f = build_tcp(peer, TCP_FIN | TCP_ACK, peer->seq, peer->ack, 0);
        return f;
    }
    if (kind < 79) /* RST */
        return build_tcp(peer, TCP_RST | (below(2) ? TCP_ACK : 0U), peer->seq, peer->ack, 0);
    if (kind < 88) { /* out of order, odd flags, old acknowledgements */
        return build_tcp(peer, rnd() & 0x3FU, peer->seq + (uint32_t)(int32_t)(below(4000) - 2000),
                         peer->ack - below(5000), below(1400));
    }
    if (kind < 96) { /* a correct frame, then damaged */
        uint32_t f = build_tcp(peer, TCP_ACK | TCP_PSH, peer->seq, peer->ack, below(200));
        uint32_t flips = 1U + below(6);
        for (uint32_t i = 0; i < flips; ++i) frame[below(f)] ^= (uint8_t)(1U << below(8));
        if (below(3) == 0) { /* header fields damaged, header checksum made right again */
            put16(frame + 24, 0);
            put16(frame + 24, checksum_finish(checksum_add(0, frame + 14, (frame[14] & 15U) * 4U)));
        }
        return f;
    }
    /* Random bytes with an IPv4 or ARP type. */
    uint32_t f = 14U + below(1500);
    for (uint32_t i = 0; i < f; ++i) frame[i] = (uint8_t)rnd();
    put16(frame + 12, below(2) ? 0x0800U : 0x0806U);
    if (below(2)) {
        frame[14] = 0x40U | (uint8_t)(5U + below(11));
        memcpy(frame + 30, my_ip, 4);
    }
    return f;
}

/* Hands one frame to the stack the way the device would. */
static void deliver(uint32_t length)
{
    volatile uint8_t *entry = receive_queue + receive_next;
    uint32_t index = below(RX_BUFFERS);
    uint32_t offset = 8U;
    if (below(50) == 0) { /* a bad entry: no such buffer, or odd sizes */
        uint32_t r = below(4);
        if (r == 0) index = RX_BUFFERS + below(200);
        else if (r == 1) { /* wraps when added to the offset; the header claims more */
            length = 0xFFFFFFFFU - below(8);
            put16(frame + 12, 0x0800U);
            frame[14] = 0x45;
            put16(frame + 16, 3000U + below(60000));
            put16(frame + 20, 0);
            memcpy(frame + 30, my_ip, 4);
            put16(frame + 24, 0);
            put16(frame + 24, checksum_finish(checksum_add(0, frame + 14, 20U)));
        }
        else if (r == 2) offset = below(65536);
        else length = below(14);
    }
    if (length > RX_BUFFER_BYTES - 8U && length < 0x10000U) length = RX_BUFFER_BYTES - 8U;
    volatile uint8_t *buffer = receive_buffer(index < RX_BUFFERS ? index : 0) + 8U;
    uint32_t copy = length < RX_BUFFER_BYTES - 8U ? length : RX_BUFFER_BYTES - 8U;
    for (uint32_t i = 0; i < copy; ++i) buffer[i] = frame[i];
    put16(entry + 2, offset);
    entry[4] = (uint8_t)(length >> 24);
    entry[5] = (uint8_t)(length >> 16);
    entry[6] = (uint8_t)(length >> 8);
    entry[7] = (uint8_t)length;
    for (uint32_t i = 8; i < 15U; ++i) entry[i] = 0;
    entry[15] = (uint8_t)index;
    entry[0] = RXQ_VALID | receive_toggle;
}

static void check_state(void)
{
    if (tci != 0) fail("current connection not put back");
    for (uint32_t i = 0; i < NET_CONN_COUNT; ++i) {
        struct tcp_conn *c = &conns[i];
        if (c->state > TCP_LAST_ACK) fail("connection state out of range");
        if (c->rx_write - c->rx_read > TCP_RX_BYTES) fail("receive buffer overfilled");
        if (c->state == TCP_LISTEN) continue;
        /* snd_una is end + 1 once our FIN is acknowledged. */
        if (c->end - c->snd_una > TCP_TX_BYTES && c->snd_una != c->end + 1U)
            fail("send buffer overfilled");
        if ((int32_t)(c->snd_nxt - c->snd_una) < 0) fail("sent before acknowledged");
        if ((int32_t)(c->snd_nxt - (c->end + 1U)) > 0) fail("sent past the end of the data");
    }
}

int main(int argc, char **argv)
{
    uint32_t steps = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : 200000U;
    if (argc > 2) rng = strtoull(argv[2], NULL, 0) | 1U;
    /* The driver set up as net_init would, without a device tree. */
    lan.unit_address = 0x71000002U;
    lan.dma_base = 0;
    lan.dma_size = ~0ULL;
    memcpy(lan.mac, our_mac, 6);
    buffer_list = new_page();
    receive_queue = new_page();
    filter_list = new_page();
    transmit = new_page();
    for (uint32_t i = 0; i < RX_PAGES; ++i) receive_pages[i] = (uintptr_t)new_page();
    for (uint32_t i = 0; i < RX_BUFFERS; ++i)
        if (!add_buffer(i)) fail("buffer not added");
    lan_ready = 1;
    for (uint32_t p = 0; p < 4U; ++p) {
        static const uint8_t ips[4][4] = {{10, 0, 2, 2}, {10, 0, 2, 3}, {10, 0, 2, 2}, {192, 168, 1, 9}};
        memcpy(peers[p].ip, ips[p], 4);
        for (uint32_t i = 0; i < 6U; ++i) peers[p].mac[i] = (uint8_t)(0x10U * p + i + 2U);
        peers[p].port = 40000U + p;
        peers[p].to_port = 4400U;
    }
    uint64_t app_writes = 0, app_reads = 0, app_closes = 0, established = 0;
    for (uint32_t step = 0; step < steps; ++step) {
        uint32_t frames = 1U + below(3);
        for (uint32_t i = 0; i < frames; ++i) deliver(make_frame());
        net_poll();
        check_state();
        uint32_t action = below(20);
        uint8_t byte, ip[4];
        static const char text[] = "Row 1\nRow 2: 0123456789 abcdefghij\nOK.\n";
        if (action < 4) {
            uint32_t slot = below(NET_SERVICE_SLOTS + NET_SESSION_SLOTS);
            if (net_service_connected(slot)) {
                net_service_write(slot, text, below(sizeof(text)));
                ++app_writes;
            }
        } else if (action < 6) {
            if (net_remote_connected()) {
                if (net_remote_mode() == 1) net_remote_write(text, below(sizeof(text)));
                else net_remote_send_raw(text, below(sizeof(text)));
                ++app_writes;
            }
        } else if (action < 12) {
            for (uint32_t slot = 0; slot < NET_SERVICE_SLOTS + NET_SESSION_SLOTS; ++slot)
                while (below(8) != 0 && net_service_read(slot, &byte)) ++app_reads;
            while (below(8) != 0 && net_remote_read(&byte)) ++app_reads;
        } else if (action == 12) {
            uint32_t slot = below(NET_SERVICE_SLOTS + NET_SESSION_SLOTS);
            if (net_service_connected(slot)) {
                net_service_close(slot);
                ++app_closes;
            }
        } else if (action == 13 && net_remote_connected() && below(4) == 0) {
            net_remote_close();
            ++app_closes;
        } else if (action < 17) {
            now += below(4) == 0 ? open400i_timebase_hz : open400i_timebase_hz / 50U;
        }
        for (uint32_t slot = 0; slot < NET_SERVICE_SLOTS + NET_SESSION_SLOTS; ++slot)
            if (net_service_event(slot, ip) & 1) ++established;
        if (net_remote_event(ip) & 1) ++established;
        check_state();
    }
    printf("steps %u, frames in %llu, frames out %llu (TCP %llu), dropped %llu, "
           "connections %llu, writes %llu, bytes read %llu, closes %llu\n",
           steps, (unsigned long long)counts.frames_in, (unsigned long long)sent_frames,
           (unsigned long long)sent_tcp, (unsigned long long)counts.dropped,
           (unsigned long long)established, (unsigned long long)app_writes,
           (unsigned long long)app_reads, (unsigned long long)app_closes);
    if (established == 0 || app_reads == 0 || counts.pings_answered == 0 ||
        counts.udp_echoed == 0)
        fail("the generator never reached a connection, data, a ping or an echo");
    printf("net fuzz OK\n");
    return 0;
}
