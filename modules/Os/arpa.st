
_ARPA_INET_H :: 1;
_NETINET_IN_H :: 1;
_SYS_SOCKET_H :: 1;
_SYS_SELECT_H :: 1;
PF_UNSPEC :: 0;
PF_LOCAL :: 1;
PF_UNIX :: 1;
PF_FILE :: 1;
PF_INET :: 2;
PF_AX25 :: 3;
PF_IPX :: 4;
PF_APPLETALK :: 5;
PF_NETROM :: 6;
PF_BRIDGE :: 7;
PF_ATMPVC :: 8;
PF_X25 :: 9;
PF_INET6 :: 10;
PF_ROSE :: 11;
PF_DECnet :: 12;
PF_NETBEUI :: 13;
PF_SECURITY :: 14;
PF_KEY :: 15;
PF_NETLINK :: 16;
PF_ROUTE :: 16;
PF_PACKET :: 17;
PF_ASH :: 18;
PF_ECONET :: 19;
PF_ATMSVC :: 20;
PF_RDS :: 21;
PF_SNA :: 22;
PF_IRDA :: 23;
PF_PPPOX :: 24;
PF_WANPIPE :: 25;
PF_LLC :: 26;
PF_IB :: 27;
PF_MPLS :: 28;
PF_CAN :: 29;
PF_TIPC :: 30;
PF_BLUETOOTH :: 31;
PF_IUCV :: 32;
PF_RXRPC :: 33;
PF_ISDN :: 34;
PF_PHONET :: 35;
PF_IEEE802154 :: 36;
PF_CAIF :: 37;
PF_ALG :: 38;
PF_NFC :: 39;
PF_VSOCK :: 40;
PF_KCM :: 41;
PF_QIPCRTR :: 42;
PF_SMC :: 43;
PF_XDP :: 44;
PF_MCTP :: 45;
PF_MAX :: 46;
AF_UNSPEC :: 0;
AF_LOCAL :: 1;
AF_UNIX :: 1;
AF_FILE :: 1;
AF_INET :: 2;
AF_AX25 :: 3;
AF_IPX :: 4;
AF_APPLETALK :: 5;
AF_NETROM :: 6;
AF_BRIDGE :: 7;
AF_ATMPVC :: 8;
AF_X25 :: 9;
AF_INET6 :: 10;
AF_ROSE :: 11;
AF_DECnet :: 12;
AF_NETBEUI :: 13;
AF_SECURITY :: 14;
AF_KEY :: 15;
AF_NETLINK :: 16;
AF_ROUTE :: 16;
AF_PACKET :: 17;
AF_ASH :: 18;
AF_ECONET :: 19;
AF_ATMSVC :: 20;
AF_RDS :: 21;
AF_SNA :: 22;
AF_IRDA :: 23;
AF_PPPOX :: 24;
AF_WANPIPE :: 25;
AF_LLC :: 26;
AF_IB :: 27;
AF_MPLS :: 28;
AF_CAN :: 29;
AF_TIPC :: 30;
AF_BLUETOOTH :: 31;
AF_IUCV :: 32;
AF_RXRPC :: 33;
AF_ISDN :: 34;
AF_PHONET :: 35;
AF_IEEE802154 :: 36;
AF_CAIF :: 37;
AF_ALG :: 38;
AF_NFC :: 39;
AF_VSOCK :: 40;
AF_KCM :: 41;
AF_QIPCRTR :: 42;
AF_SMC :: 43;
AF_XDP :: 44;
AF_MCTP :: 45;
AF_MAX :: 46;
SOL_RAW :: 255;
SOL_DECNET :: 261;
SOL_X25 :: 262;
SOL_PACKET :: 263;
SOL_ATM :: 264;
SOL_AAL :: 265;
SOL_IRDA :: 266;
SOL_NETBEUI :: 267;
SOL_LLC :: 268;
SOL_DCCP :: 269;
SOL_NETLINK :: 270;
SOL_TIPC :: 271;
SOL_RXRPC :: 272;
SOL_PPPOL2TP :: 273;
SOL_BLUETOOTH :: 274;
SOL_PNPIPE :: 275;
SOL_RDS :: 276;
SOL_IUCV :: 277;
SOL_CAIF :: 278;
SOL_ALG :: 279;
SOL_NFC :: 280;
SOL_KCM :: 281;
SOL_TLS :: 282;
SOL_XDP :: 283;
SOL_MPTCP :: 284;
SOL_MCTP :: 285;
SOL_SMC :: 286;
SOL_VSOCK :: 287;
SOMAXCONN :: 4096;
_BITS_SOCKADDR_H :: 1;
_SS_SIZE :: 128;
FIOSETOWN :: 35073;
SIOCSPGRP :: 35074;
FIOGETOWN :: 35075;
SIOCGPGRP :: 35076;
SIOCATMARK :: 35077;
SIOCGSTAMP_OLD :: 35078;
SIOCGSTAMPNS_OLD :: 35079;
SOL_SOCKET :: 1;
SO_DEBUG :: 1;
SO_REUSEADDR :: 2;
SO_TYPE :: 3;
SO_ERROR :: 4;
SO_DONTROUTE :: 5;
SO_BROADCAST :: 6;
SO_SNDBUF :: 7;
SO_RCVBUF :: 8;
SO_SNDBUFFORCE :: 32;
SO_RCVBUFFORCE :: 33;
SO_KEEPALIVE :: 9;
SO_OOBINLINE :: 10;
SO_NO_CHECK :: 11;
SO_PRIORITY :: 12;
SO_LINGER :: 13;
SO_BSDCOMPAT :: 14;
SO_REUSEPORT :: 15;
SO_PASSCRED :: 16;
SO_PEERCRED :: 17;
SO_RCVLOWAT :: 18;
SO_SNDLOWAT :: 19;
SO_RCVTIMEO_OLD :: 20;
SO_SNDTIMEO_OLD :: 21;
SO_SECURITY_AUTHENTICATION :: 22;
SO_SECURITY_ENCRYPTION_TRANSPORT :: 23;
SO_SECURITY_ENCRYPTION_NETWORK :: 24;
SO_BINDTODEVICE :: 25;
SO_ATTACH_FILTER :: 26;
SO_DETACH_FILTER :: 27;
SO_GET_FILTER :: 26;
SO_PEERNAME :: 28;
SO_ACCEPTCONN :: 30;
SO_PEERSEC :: 31;
SO_PASSSEC :: 34;
SO_MARK :: 36;
SO_PROTOCOL :: 38;
SO_DOMAIN :: 39;
SO_RXQ_OVFL :: 40;
SO_WIFI_STATUS :: 41;
SCM_WIFI_STATUS :: 41;
SO_PEEK_OFF :: 42;
SO_NOFCS :: 43;
SO_LOCK_FILTER :: 44;
SO_SELECT_ERR_QUEUE :: 45;
SO_BUSY_POLL :: 46;
SO_MAX_PACING_RATE :: 47;
SO_BPF_EXTENSIONS :: 48;
SO_INCOMING_CPU :: 49;
SO_ATTACH_BPF :: 50;
SO_DETACH_BPF :: 27;
SO_ATTACH_REUSEPORT_CBPF :: 51;
SO_ATTACH_REUSEPORT_EBPF :: 52;
SO_CNX_ADVICE :: 53;
SCM_TIMESTAMPING_OPT_STATS :: 54;
SO_MEMINFO :: 55;
SO_INCOMING_NAPI_ID :: 56;
SO_COOKIE :: 57;
SCM_TIMESTAMPING_PKTINFO :: 58;
SO_PEERGROUPS :: 59;
SO_ZEROCOPY :: 60;
SO_TXTIME :: 61;
SCM_TXTIME :: 61;
SO_BINDTOIFINDEX :: 62;
SO_TIMESTAMP_OLD :: 29;
SO_TIMESTAMPNS_OLD :: 35;
SO_TIMESTAMPING_OLD :: 37;
SO_TIMESTAMP_NEW :: 63;
SO_TIMESTAMPNS_NEW :: 64;
SO_TIMESTAMPING_NEW :: 65;
SO_RCVTIMEO_NEW :: 66;
SO_SNDTIMEO_NEW :: 67;
SO_DETACH_REUSEPORT_BPF :: 68;
SO_PREFER_BUSY_POLL :: 69;
SO_BUSY_POLL_BUDGET :: 70;
SO_NETNS_COOKIE :: 71;
SO_BUF_LOCK :: 72;
SO_RESERVE_MEM :: 73;
SO_TXREHASH :: 74;
SO_RCVMARK :: 75;
SO_PASSPIDFD :: 76;
SO_PEERPIDFD :: 77;
SO_DEVMEM_LINEAR :: 78;
SCM_DEVMEM_LINEAR :: 78;
SO_DEVMEM_DMABUF :: 79;
SCM_DEVMEM_DMABUF :: 79;
SO_DEVMEM_DONTNEED :: 80;
SO_TIMESTAMP :: 29;
SO_TIMESTAMPNS :: 35;
SO_TIMESTAMPING :: 37;
SO_RCVTIMEO :: 20;
SO_SNDTIMEO :: 21;
SCM_TIMESTAMP :: 29;
SCM_TIMESTAMPNS :: 35;
SCM_TIMESTAMPING :: 37;
IP_OPTIONS :: 4;
IP_HDRINCL :: 3;
IP_TOS :: 1;
IP_TTL :: 2;
IP_RECVOPTS :: 6;
IP_RETOPTS :: 7;
IP_MULTICAST_IF :: 32;
IP_MULTICAST_TTL :: 33;
IP_MULTICAST_LOOP :: 34;
IP_ADD_MEMBERSHIP :: 35;
IP_DROP_MEMBERSHIP :: 36;
IP_UNBLOCK_SOURCE :: 37;
IP_BLOCK_SOURCE :: 38;
IP_ADD_SOURCE_MEMBERSHIP :: 39;
IP_DROP_SOURCE_MEMBERSHIP :: 40;
IP_MSFILTER :: 41;
MCAST_JOIN_GROUP :: 42;
MCAST_BLOCK_SOURCE :: 43;
MCAST_UNBLOCK_SOURCE :: 44;
MCAST_LEAVE_GROUP :: 45;
MCAST_JOIN_SOURCE_GROUP :: 46;
MCAST_LEAVE_SOURCE_GROUP :: 47;
MCAST_MSFILTER :: 48;
IP_MULTICAST_ALL :: 49;
IP_UNICAST_IF :: 50;
MCAST_EXCLUDE :: 0;
MCAST_INCLUDE :: 1;
IP_ROUTER_ALERT :: 5;
IP_PKTINFO :: 8;
IP_PKTOPTIONS :: 9;
IP_PMTUDISC :: 10;
IP_MTU_DISCOVER :: 10;
IP_RECVERR :: 11;
IP_RECVTTL :: 12;
IP_RECVTOS :: 13;
IP_MTU :: 14;
IP_FREEBIND :: 15;
IP_IPSEC_POLICY :: 16;
IP_XFRM_POLICY :: 17;
IP_PASSSEC :: 18;
IP_TRANSPARENT :: 19;
IP_ORIGDSTADDR :: 20;
IP_RECVORIGDSTADDR :: 20;
IP_MINTTL :: 21;
IP_NODEFRAG :: 22;
IP_CHECKSUM :: 23;
IP_BIND_ADDRESS_NO_PORT :: 24;
IP_RECVFRAGSIZE :: 25;
IP_RECVERR_RFC4884 :: 26;
IP_PMTUDISC_DONT :: 0;
IP_PMTUDISC_WANT :: 1;
IP_PMTUDISC_DO :: 2;
IP_PMTUDISC_PROBE :: 3;
IP_PMTUDISC_INTERFACE :: 4;
IP_PMTUDISC_OMIT :: 5;
IP_LOCAL_PORT_RANGE :: 51;
IP_PROTOCOL :: 52;
SOL_IP :: 0;
IP_DEFAULT_MULTICAST_TTL :: 1;
IP_DEFAULT_MULTICAST_LOOP :: 1;
IP_MAX_MEMBERSHIPS :: 20;
IPV6_ADDRFORM :: 1;
IPV6_2292PKTINFO :: 2;
IPV6_2292HOPOPTS :: 3;
IPV6_2292DSTOPTS :: 4;
IPV6_2292RTHDR :: 5;
IPV6_2292PKTOPTIONS :: 6;
IPV6_CHECKSUM :: 7;
IPV6_2292HOPLIMIT :: 8;
IPV6_NEXTHOP :: 9;
IPV6_AUTHHDR :: 10;
IPV6_UNICAST_HOPS :: 16;
IPV6_MULTICAST_IF :: 17;
IPV6_MULTICAST_HOPS :: 18;
IPV6_MULTICAST_LOOP :: 19;
IPV6_JOIN_GROUP :: 20;
IPV6_LEAVE_GROUP :: 21;
IPV6_ROUTER_ALERT :: 22;
IPV6_MTU_DISCOVER :: 23;
IPV6_MTU :: 24;
IPV6_RECVERR :: 25;
IPV6_V6ONLY :: 26;
IPV6_JOIN_ANYCAST :: 27;
IPV6_LEAVE_ANYCAST :: 28;
IPV6_MULTICAST_ALL :: 29;
IPV6_ROUTER_ALERT_ISOLATE :: 30;
IPV6_RECVERR_RFC4884 :: 31;
IPV6_IPSEC_POLICY :: 34;
IPV6_XFRM_POLICY :: 35;
IPV6_HDRINCL :: 36;
IPV6_RECVPKTINFO :: 49;
IPV6_PKTINFO :: 50;
IPV6_RECVHOPLIMIT :: 51;
IPV6_HOPLIMIT :: 52;
IPV6_RECVHOPOPTS :: 53;
IPV6_HOPOPTS :: 54;
IPV6_RTHDRDSTOPTS :: 55;
IPV6_RECVRTHDR :: 56;
IPV6_RTHDR :: 57;
IPV6_RECVDSTOPTS :: 58;
IPV6_DSTOPTS :: 59;
IPV6_RECVPATHMTU :: 60;
IPV6_PATHMTU :: 61;
IPV6_DONTFRAG :: 62;
IPV6_RECVTCLASS :: 66;
IPV6_TCLASS :: 67;
IPV6_AUTOFLOWLABEL :: 70;
IPV6_ADDR_PREFERENCES :: 72;
IPV6_MINHOPCOUNT :: 73;
IPV6_ORIGDSTADDR :: 74;
IPV6_RECVORIGDSTADDR :: 74;
IPV6_TRANSPARENT :: 75;
IPV6_UNICAST_IF :: 76;
IPV6_RECVFRAGSIZE :: 77;
IPV6_FREEBIND :: 78;
IPV6_ADD_MEMBERSHIP :: 20;
IPV6_DROP_MEMBERSHIP :: 21;
IPV6_RXHOPOPTS :: 54;
IPV6_RXDSTOPTS :: 59;
IPV6_PMTUDISC_DONT :: 0;
IPV6_PMTUDISC_WANT :: 1;
IPV6_PMTUDISC_DO :: 2;
IPV6_PMTUDISC_PROBE :: 3;
IPV6_PMTUDISC_INTERFACE :: 4;
IPV6_PMTUDISC_OMIT :: 5;
SOL_IPV6 :: 41;
SOL_ICMPV6 :: 58;
IPV6_RTHDR_LOOSE :: 0;
IPV6_RTHDR_STRICT :: 1;
IPV6_RTHDR_TYPE_0 :: 0;
IN_CLASSA_NET :: cast(u32) 4278190080;
IN_CLASSA_NSHIFT :: 24;
IN_CLASSA_HOST :: 16777215;
IN_CLASSA_MAX :: 128;
IN_CLASSB_NET :: cast(u32) 4294901760;
IN_CLASSB_NSHIFT :: 16;
IN_CLASSB_HOST :: 65535;
IN_CLASSB_MAX :: 65536;
IN_CLASSC_NET :: cast(u32) 4294967040;
IN_CLASSC_NSHIFT :: 8;
IN_CLASSC_HOST :: 255;
INADDR_ANY :: 0;
INADDR_BROADCAST :: cast(u32) 4294967295;
INADDR_NONE :: cast(u32) 4294967295;
INADDR_DUMMY :: cast(u32) 3221225480;
IN_LOOPBACKNET :: 127;
INADDR_LOOPBACK :: 2130706433;
INADDR_UNSPEC_GROUP :: cast(u32) 3758096384;
INADDR_ALLHOSTS_GROUP :: cast(u32) 3758096385;
INADDR_ALLRTRS_GROUP :: cast(u32) 3758096386;
INADDR_ALLSNOOPERS_GROUP :: cast(u32) 3758096490;
INADDR_MAX_LOCAL_GROUP :: cast(u32) 3758096639;
INET_ADDRSTRLEN :: 16;
INET6_ADDRSTRLEN :: 46;
MSG_OOB :: 1;
MSG_PEEK :: 2;
MSG_DONTROUTE :: 4;
MSG_CTRUNC :: 8;
MSG_PROXY :: 16;
MSG_TRUNC :: 32;
MSG_DONTWAIT :: 64;
MSG_EOR :: 128;
MSG_WAITALL :: 256;
MSG_FIN :: 512;
MSG_SYN :: 1024;
MSG_CONFIRM :: 2048;
MSG_RST :: 4096;
MSG_ERRQUEUE :: 8192;
MSG_NOSIGNAL :: 16384;
MSG_MORE :: 32768;
MSG_WAITFORONE :: 65536;
MSG_BATCH :: 262144;
MSG_SOCK_DEVMEM :: 33554432;
MSG_ZEROCOPY :: 67108864;
MSG_FASTOPEN :: 536870912;
MSG_CMSG_CLOEXEC :: 1073741824;
SCM_RIGHTS :: 1;
SHUT_RD :: 0;
SHUT_WR :: 1;
SHUT_RDWR :: 2;
IPPROTO_IP :: 0;
IPPROTO_ICMP :: 1;
IPPROTO_IGMP :: 2;
IPPROTO_IPIP :: 4;
IPPROTO_TCP :: 6;
IPPROTO_EGP :: 8;
IPPROTO_PUP :: 12;
IPPROTO_UDP :: 17;
IPPROTO_IDP :: 22;
IPPROTO_TP :: 29;
IPPROTO_DCCP :: 33;
IPPROTO_IPV6 :: 41;
IPPROTO_RSVP :: 46;
IPPROTO_GRE :: 47;
IPPROTO_ESP :: 50;
IPPROTO_AH :: 51;
IPPROTO_MTP :: 92;
IPPROTO_BEETPH :: 94;
IPPROTO_ENCAP :: 98;
IPPROTO_PIM :: 103;
IPPROTO_COMP :: 108;
IPPROTO_L2TP :: 115;
IPPROTO_SCTP :: 132;
IPPROTO_UDPLITE :: 136;
IPPROTO_MPLS :: 137;
IPPROTO_ETHERNET :: 143;
IPPROTO_RAW :: 255;
IPPROTO_SMC :: 256;
IPPROTO_MPTCP :: 262;
IPPROTO_MAX :: 263;
IPPROTO_HOPOPTS :: 0;
IPPROTO_ROUTING :: 43;
IPPROTO_FRAGMENT :: 44;
IPPROTO_ICMPV6 :: 58;
IPPROTO_NONE :: 59;
IPPROTO_DSTOPTS :: 60;
IPPROTO_MH :: 135;
IPPORT_ECHO :: 7;
IPPORT_DISCARD :: 9;
IPPORT_SYSTAT :: 11;
IPPORT_DAYTIME :: 13;
IPPORT_NETSTAT :: 15;
IPPORT_FTP :: 21;
IPPORT_TELNET :: 23;
IPPORT_SMTP :: 25;
IPPORT_TIMESERVER :: 37;
IPPORT_NAMESERVER :: 42;
IPPORT_WHOIS :: 43;
IPPORT_MTP :: 57;
IPPORT_TFTP :: 69;
IPPORT_RJE :: 77;
IPPORT_FINGER :: 79;
IPPORT_TTYLINK :: 87;
IPPORT_SUPDUP :: 95;
IPPORT_EXECSERVER :: 512;
IPPORT_LOGINSERVER :: 513;
IPPORT_CMDSERVER :: 514;
IPPORT_EFSSERVER :: 520;
IPPORT_BIFFUDP :: 512;
IPPORT_WHOSERVER :: 513;
IPPORT_ROUTESERVER :: 520;
IPPORT_RESERVED :: 1024;
IPPORT_USERRESERVED :: 5000;

struct timespec {
    tv_sec: i64;
    tv_nsec: i64;
}

struct __sigset_t {
    __val: [16]u64;
}

struct iovec {
    iov_base: *void;
    iov_len: u64;
}

struct timeval {
    tv_sec: i64;
    tv_usec: i64;
}

struct fd_set {
    __fds_bits: [16]i64;
}

extern fn select(__nfds: i32, __readfds: *fd_set, __writefds: *fd_set, __exceptfds: *fd_set, __timeout: *timeval) -> i32;

extern fn pselect(__nfds: i32, __readfds: *fd_set, __writefds: *fd_set, __exceptfds: *fd_set, __timeout: *timespec, __sigmask: *__sigset_t) -> i32;

struct __atomic_wide_counter #union {
    __value64: u64;
    __value32: struct {
        __low: u32;
        __high: u32;
    }
}

enum __socket_type {
    STREAM := 1,
    DGRAM := 2,
    RAW := 3,
    RDM := 4,
    SEQPACKET := 5,
    DCCP := 6,
    PACKET := 10,
    CLOEXEC := 524288,
    NONBLOCK := 2048,
}

struct sockaddr {
    sa_family: u16;
    sa_data: [14]char;
}

struct sockaddr_storage {
    ss_family: u16;
    __ss_padding: [118]char;
    __ss_align: u64;
}

struct msghdr {
    msg_name: *void;
    msg_namelen: u32;
    msg_iov: *iovec;
    msg_iovlen: u64;
    msg_control: *void;
    msg_controllen: u64;
    msg_flags: i32;
}

struct cmsghdr {
    cmsg_len: u64;
    cmsg_level: i32;
    cmsg_type: i32;
    // flexible array member '__cmsg_data' omitted
}

extern fn __cmsg_nxthdr(__mhdr: *msghdr, __cmsg: *cmsghdr) -> *cmsghdr;

struct __kernel_fd_set {
    fds_bits: [16]u64;
}

using __kernel_sighandler_t *fn(a0: i32) -> void;

struct __kernel_fsid_t {
    val: [2]i32;
}

struct linger {
    l_onoff: i32;
    l_linger: i32;
}

extern fn socket(__domain: i32, __type: i32, __protocol: i32) -> i32;

extern fn socketpair(__domain: i32, __type: i32, __protocol: i32, __fds: *i32) -> i32;

extern fn bind(__fd: i32, __addr: *sockaddr, __len: u32) -> i32;

extern fn getsockname(__fd: i32, __addr: *sockaddr, __len: *u32) -> i32;

extern fn connect(__fd: i32, __addr: *sockaddr, __len: u32) -> i32;

extern fn getpeername(__fd: i32, __addr: *sockaddr, __len: *u32) -> i32;

extern fn send(__fd: i32, __buf: *void, __n: u64, __flags: i32) -> i64;

extern fn recv(__fd: i32, __buf: *void, __n: u64, __flags: i32) -> i64;

extern fn sendto(__fd: i32, __buf: *void, __n: u64, __flags: i32, __addr: *sockaddr, __addr_len: u32) -> i64;

extern fn recvfrom(__fd: i32, __buf: *void, __n: u64, __flags: i32, __addr: *sockaddr, __addr_len: *u32) -> i64;

extern fn sendmsg(__fd: i32, __message: *msghdr, __flags: i32) -> i64;

extern fn recvmsg(__fd: i32, __message: *msghdr, __flags: i32) -> i64;

extern fn getsockopt(__fd: i32, __level: i32, __optname: i32, __optval: *void, __optlen: *u32) -> i32;

extern fn setsockopt(__fd: i32, __level: i32, __optname: i32, __optval: *void, __optlen: u32) -> i32;

extern fn listen(__fd: i32, __n: i32) -> i32;

extern fn accept(__fd: i32, __addr: *sockaddr, __addr_len: *u32) -> i32;

extern fn shutdown(__fd: i32, __how: i32) -> i32;

extern fn sockatmark(__fd: i32) -> i32;

extern fn isfdtype(__fd: i32, __fdtype: i32) -> i32;

struct in_addr {
    s_addr: u32;
}

struct ip_opts {
    ip_dst: in_addr;
    ip_opts: [40]char;
}

struct in_pktinfo {
    ipi_ifindex: i32;
    ipi_spec_dst: in_addr;
    ipi_addr: in_addr;
}

struct in6_addr {
    __in6_u: struct #union {
        __u6_addr8: [16]u8;
        __u6_addr16: [8]u16;
        __u6_addr32: [4]u32;
    }
}

extern in6addr_any: in6_addr;

extern in6addr_loopback: in6_addr;

struct sockaddr_in {
    sin_family: u16;
    sin_port: u16;
    sin_addr: in_addr;
    sin_zero: [8]u8;
}

struct sockaddr_in6 {
    sin6_family: u16;
    sin6_port: u16;
    sin6_flowinfo: u32;
    sin6_addr: in6_addr;
    sin6_scope_id: u32;
}

struct ip_mreq {
    imr_multiaddr: in_addr;
    imr_interface: in_addr;
}

struct ip_mreqn {
    imr_multiaddr: in_addr;
    imr_address: in_addr;
    imr_ifindex: i32;
}

struct ip_mreq_source {
    imr_multiaddr: in_addr;
    imr_interface: in_addr;
    imr_sourceaddr: in_addr;
}

struct ipv6_mreq {
    ipv6mr_multiaddr: in6_addr;
    ipv6mr_interface: u32;
}

struct group_req {
    gr_interface: u32;
    gr_group: sockaddr_storage;
}

struct group_source_req {
    gsr_interface: u32;
    gsr_group: sockaddr_storage;
    gsr_source: sockaddr_storage;
}

struct ip_msfilter {
    imsf_multiaddr: in_addr;
    imsf_interface: in_addr;
    imsf_fmode: u32;
    imsf_numsrc: u32;
    imsf_slist: [1]in_addr;
}

struct group_filter {
    gf_interface: u32;
    gf_group: sockaddr_storage;
    gf_fmode: u32;
    gf_numsrc: u32;
    gf_slist: [1]sockaddr_storage;
}

extern fn ntohl(__netlong: u32) -> u32;

extern fn ntohs(__netshort: u16) -> u16;

extern fn htonl(__hostlong: u32) -> u32;

extern fn htons(__hostshort: u16) -> u16;

extern fn bindresvport(__sockfd: i32, __sock_in: *sockaddr_in) -> i32;

extern fn bindresvport6(__sockfd: i32, __sock_in: *sockaddr_in6) -> i32;

extern fn inet_addr(__cp: *char) -> u32;

extern fn inet_lnaof(__in: in_addr) -> u32;

extern fn inet_makeaddr(__net: u32, __host: u32) -> in_addr;

extern fn inet_netof(__in: in_addr) -> u32;

extern fn inet_network(__cp: *char) -> u32;

extern fn inet_ntoa(__in: in_addr) -> *char;

extern fn inet_pton(__af: i32, __cp: *char, __buf: *void) -> i32;

extern fn inet_ntop(__af: i32, __cp: *void, __buf: *char, __len: u32) -> *char;

extern fn inet_aton(__cp: *char, __inp: *in_addr) -> i32;

extern fn inet_neta(__net: u32, __buf: *char, __len: u64) -> *char;

extern fn inet_net_ntop(__af: i32, __cp: *void, __bits: i32, __buf: *char, __len: u64) -> *char;

extern fn inet_net_pton(__af: i32, __cp: *char, __buf: *void, __len: u64) -> i32;

extern fn inet_nsap_addr(__cp: *char, __buf: *u8, __len: i32) -> u32;

extern fn inet_nsap_ntoa(__len: i32, __cp: *u8, __buf: *char) -> *char;

