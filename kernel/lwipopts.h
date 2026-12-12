#pragma once
#define NO_SYS 1
#define LWIP_SOCKET 0
#define LWIP_NETCONN 0
#define LWIP_NETIF_API 0
#define LWIP_IPV4 1
#define LWIP_IPV6 0
#define LWIP_RAW 1
#define LWIP_TCP 1
#define LWIP_UDP 1
#define LWIP_ICMP 1
#define LWIP_ETHERNET 1
#define LWIP_ARP 1
#define LWIP_DHCP 1
/* The target is an isolated per-VM NAT segment with a single DHCP server. */
#define LWIP_DHCP_DOES_ACD_CHECK 0
#define LWIP_DNS 1
#define LWIP_NETIF_STATUS_CALLBACK 1
#define MEM_ALIGNMENT 8
#define MEM_SIZE (6 * 1024 * 1024)
#define MEMP_NUM_TCP_PCB 144
#define MEMP_NUM_TCP_SEG 2048
#define MEMP_NUM_UDP_PCB 64
#define MEMP_NUM_PBUF 1024
#define PBUF_POOL_SIZE 2048
#define PBUF_POOL_BUFSIZE 1616
#define TCP_MSS 1460
#define TCP_WND (44 * TCP_MSS)
#define TCP_SND_BUF (32 * TCP_MSS)
#define TCP_SND_QUEUELEN 128
#define TCP_QUEUE_OOSEQ 1
#define TCP_MAXRTX 8
#define TCP_SYNMAXRTX 4
#define LWIP_STATS 0
#define LWIP_TCP_KEEPALIVE 1
#define LWIP_NETIF_LOOPBACK 1
#define LWIP_HAVE_LOOPIF 0
#define IP_REASSEMBLY 1
#define LWIP_CHKSUM_ALGORITHM 2
#define SYS_LIGHTWEIGHT_PROT 0
