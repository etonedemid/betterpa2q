/*
 * pa2q-ipa: set up the IPA data path for mobile data, as Android's netmgrd
 * does (vendor/etc/data/netmgr_config.xml, listitem "pakala" = SM8750).
 *
 *   pa2q-ipa query              read-only: driver, features, endpoints
 *   pa2q-ipa init               pipe formats (egress/ingress v2), once per
 *                               modem start: without them rmnet_ipa0 drops
 *                               every uplink packet ("pipe is not valid").
 *                               Hardware GRO goes on first (rx-gro-hw, an
 *                               ethtool feature), as netmgrd does, for the
 *                               coalescing pipe (that one still reports
 *                               status 1 here; downlink uses the default
 *                               WAN pipe, which is enough)
 *   pa2q-ipa link IFNAME [MUXID [FLAGS]]
 *                               register a ModemManager data link (qmapmux0.N
 *                               on rmnet_ipa0) with IPA as a mux channel, and
 *                               set its rmnet_core flags (default 0x31):
 *                               deaggregation, coalescing and the QMAPv5
 *                               downlink checksum header, but no uplink one.
 *                               The uplink pipe takes plain QMAP (4-byte
 *                               header, no checksum offload): with the v5
 *                               header in front of the IP header IPA matches
 *                               none of the modem's uplink rules and routes
 *                               every packet back to the AP's LAN pipe, where
 *                               it is dropped. MUXID defaults to the link's.
 *
 * The ioctls are rmnet_ipa3's private ones on rmnet_ipa0 (0x89FD extended,
 * 0x89FE extended v2), from Qualcomm's uapi msm_rmnet.h. The link flags are
 * Qualcomm rmnet_core's (datarmnet), numbered differently from upstream
 * rmnet's, so iproute2 can't set them: RTM_NEWLINK with IFLA_RMNET_FLAGS.
 * Qualcomm's rmnet_changelink() reads IFLA_LINK without checking for it (a
 * request without one is a NULL dereference, a kernel crash), so it goes in
 * too; the flags it applies are the port's (rmnet_ipa0), for all its links.
 *
 * Build: gcc -O2 -Wall -o pa2q-ipa pa2q-ipa.c
 */
#include <errno.h>
#include <linux/ethtool.h>
#include <linux/sockios.h>
#include <linux/if_link.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#define PHYS "rmnet_ipa0"

#define RMNET_IOCTL_EXTENDED 0x89FD
#define RMNET_IOCTL_EXTENDED_V2 0x89FE

#define RMNET_IOCTL_GET_SUPPORTED_FEATURES 0x0000
#define RMNET_IOCTL_GET_MRU 0x0002
#define RMNET_IOCTL_GET_EPID 0x0003
#define RMNET_IOCTL_GET_DRIVER_NAME 0x0004
#define RMNET_IOCTL_ADD_MUX_CHANNEL 0x0005
#define RMNET_IOCTL_GET_EP_PAIR 0x0010
#define RMNET_IOCTL_SET_SLEEP_STATE 0x0014

#define RMNET_IOCTL_SET_EGRESS_DATA_FORMAT_V2 0x0000
#define RMNET_IOCTL_SET_INGRESS_DATA_FORMAT_V2 0x0001

/* Qualcomm rmnet_core link flags */
#define QC_INGRESS_DEAGGREGATION (1U << 0)
#define QC_INGRESS_COALESCE (1U << 4)
#define QC_INGRESS_MAP_CKSUMV5 (1U << 5)
#define QC_EGRESS_MAP_CKSUMV5 (1U << 6)
#define RMNET_IFLA_MUX_ID 1
#define RMNET_IFLA_FLAGS 2
#define LINK_FLAGS (QC_INGRESS_DEAGGREGATION | QC_INGRESS_COALESCE | \
		    QC_INGRESS_MAP_CKSUMV5)

struct rmnet_egress_param {
	uint32_t egress_ep_type, pipe_setup_status, cs_offload_en, aggr_en;
	uint32_t ulso_en, ipid_min_max_idx, int_modt, int_modc;
};

struct rmnet_ingress_param {
	uint32_t ingress_ep_type, pipe_setup_status, cs_offload_en, buff_size;
	uint32_t agg_byte_limit, agg_time_limit, agg_pkt_limit, int_modt, int_modc;
	uint32_t padding;
};

struct format_v2 {
	uint64_t param_ptr;
	uint32_t param_size, number_of_eps;
};

struct rmnet_ioctl_extended_s_v2 {
	uint64_t ioctl_ptr;
	uint32_t ioctl_data_size, extended_v2_ioctl_type;
};

struct rmnet_ioctl_extended_s {
	uint32_t extended_ioctl;
	union {
		uint32_t data;
		char if_name[IFNAMSIZ];
		struct {
			uint32_t mux_id;
			char vchannel_name[IFNAMSIZ];
		} rmnet_mux_val;
		struct {
			uint32_t consumer_pipe_num, producer_pipe_num;
		} ipa_ep_pair;
		char pad[64]; /* room for newer kernels' larger members */
	} u;
};

/* netmgr_config.xml, pakala: egress_ep_configs and ingress_ep_configs */
static const struct rmnet_egress_param egress[] = {
	/* type status cs  agg ulso ipid modt modc */
	{ 0, 0, 1, 1, 1, 0, 16, 20 }, /* default (WAN producer) */
	{ 1, 0, 1, 0, 0, 0, 16, 1 },  /* low-latency control */
	{ 2, 0, 1, 0, 0, 0, 16, 20 }, /* low-latency data */
};

static const struct rmnet_ingress_param ingress[] = {
	/* type status cs buff   bytes  time pkts modt modc */
	{ 0, 0, 1, 32768, 64844, 500, 63, 16, 20, 0 }, /* coalescing */
	{ 1, 0, 1, 32768, 64844, 500, 63, 16, 20, 0 }, /* default (WAN consumer) */
	{ 2, 0, 1, 4096, 0, 0, 0, 16, 1, 0 },          /* low-latency control */
	{ 3, 0, 1, 4096, 0, 0, 1, 16, 20, 0 },         /* low-latency data */
};

static int sock;

static int ext(struct rmnet_ioctl_extended_s *e)
{
	struct ifreq ifr;

	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, IFNAMSIZ, "%s", PHYS);
	ifr.ifr_data = (void *)e;
	return ioctl(sock, RMNET_IOCTL_EXTENDED, &ifr);
}

static int ext_v2(uint32_t type, void *data, uint32_t size)
{
	struct rmnet_ioctl_extended_s_v2 e = {
		.ioctl_ptr = (uintptr_t)data,
		.ioctl_data_size = size,
		.extended_v2_ioctl_type = type,
	};
	struct ifreq ifr;

	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, IFNAMSIZ, "%s", PHYS);
	ifr.ifr_data = (void *)&e;
	return ioctl(sock, RMNET_IOCTL_EXTENDED_V2, &ifr);
}

static int get(uint32_t cmd, struct rmnet_ioctl_extended_s *e)
{
	memset(e, 0, sizeof(*e));
	e->extended_ioctl = cmd;
	return ext(e);
}

static int query(void)
{
	struct rmnet_ioctl_extended_s e;

	if (get(RMNET_IOCTL_GET_DRIVER_NAME, &e) == 0)
		printf("driver: %.16s\n", e.u.if_name);
	else
		perror("GET_DRIVER_NAME");
	if (get(RMNET_IOCTL_GET_SUPPORTED_FEATURES, &e) == 0)
		printf("features: 0x%x\n", e.u.data);
	if (get(RMNET_IOCTL_GET_MRU, &e) == 0)
		printf("mru: %u\n", e.u.data);
	if (get(RMNET_IOCTL_GET_EPID, &e) == 0)
		printf("epid: %u\n", e.u.data);
	if (get(RMNET_IOCTL_GET_EP_PAIR, &e) == 0)
		printf("ep pair: consumer %u producer %u\n",
		       e.u.ipa_ep_pair.consumer_pipe_num,
		       e.u.ipa_ep_pair.producer_pipe_num);
	return 0;
}

/* Turn on an ethtool feature of rmnet_ipa0 by name, as "ethtool -K" does. */
static int feature_on(const char *name)
{
	struct {
		struct ethtool_sset_info hdr;
		uint32_t count;
	} sset = { .hdr = { .cmd = ETHTOOL_GSSET_INFO, .sset_mask = 1ULL << ETH_SS_FEATURES } };
	struct ethtool_gstrings *strings = NULL;
	struct ethtool_sfeatures *set = NULL;
	struct ifreq ifr;
	uint32_t n, i, blocks;
	int rc = 1;

	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, IFNAMSIZ, "%s", PHYS);
	ifr.ifr_data = (void *)&sset;
	if (ioctl(sock, SIOCETHTOOL, &ifr) || !sset.hdr.sset_mask) {
		perror("ethtool features");
		return 1;
	}
	n = sset.count;
	strings = calloc(1, sizeof(*strings) + n * ETH_GSTRING_LEN);
	strings->cmd = ETHTOOL_GSTRINGS;
	strings->string_set = ETH_SS_FEATURES;
	strings->len = n;
	ifr.ifr_data = (void *)strings;
	if (ioctl(sock, SIOCETHTOOL, &ifr)) {
		perror("ethtool feature names");
		goto out;
	}
	for (i = 0; i < n; i++)
		if (!strncmp((char *)strings->data + i * ETH_GSTRING_LEN, name, ETH_GSTRING_LEN))
			break;
	if (i == n) {
		fprintf(stderr, "%s: no feature %s\n", PHYS, name);
		goto out;
	}
	blocks = (n + 31) / 32;
	set = calloc(1, sizeof(*set) + blocks * sizeof(set->features[0]));
	set->cmd = ETHTOOL_SFEATURES;
	set->size = blocks;
	set->features[i / 32].valid = 1U << (i % 32);
	set->features[i / 32].requested = 1U << (i % 32);
	ifr.ifr_data = (void *)set;
	if (ioctl(sock, SIOCETHTOOL, &ifr) < 0) {
		perror(name);
		goto out;
	}
	printf("%s: %s on\n", PHYS, name);
	rc = 0;
out:
	free(strings);
	free(set);
	return rc;
}

static void sleep_state(uint32_t asleep)
{
	struct rmnet_ioctl_extended_s e;

	memset(&e, 0, sizeof(e));
	e.extended_ioctl = RMNET_IOCTL_SET_SLEEP_STATE;
	e.u.data = asleep;
	ext(&e);
}

static int init(void)
{
	struct rmnet_egress_param eg[sizeof(egress) / sizeof(egress[0])];
	struct rmnet_ingress_param in[sizeof(ingress) / sizeof(ingress[0])];
	struct format_v2 f;
	int rc = 0;
	unsigned i;

	memcpy(eg, egress, sizeof(eg));
	memcpy(in, ingress, sizeof(in));
	feature_on("rx-gro-hw"); /* before the ingress format: see the top */
	sleep_state(0); /* hold the IPA clock while the pipes are set up */

	f = (struct format_v2){ (uintptr_t)eg, sizeof(eg[0]), sizeof(eg) / sizeof(eg[0]) };
	if (ext_v2(RMNET_IOCTL_SET_EGRESS_DATA_FORMAT_V2, &f, sizeof(f))) {
		perror("egress format");
		rc = 1;
	}
	for (i = 0; i < sizeof(eg) / sizeof(eg[0]); i++)
		printf("egress %u: status %u\n", eg[i].egress_ep_type, eg[i].pipe_setup_status);

	f = (struct format_v2){ (uintptr_t)in, sizeof(in[0]), sizeof(in) / sizeof(in[0]) };
	if (ext_v2(RMNET_IOCTL_SET_INGRESS_DATA_FORMAT_V2, &f, sizeof(f))) {
		perror("ingress format");
		rc = 1;
	}
	for (i = 0; i < sizeof(in) / sizeof(in[0]); i++)
		printf("ingress %u: status %u\n", in[i].ingress_ep_type, in[i].pipe_setup_status);

	sleep_state(1);
	return rc;
}

static int set_flags(const char *ifname, uint32_t flags)
{
	struct {
		struct nlmsghdr n;
		struct ifinfomsg i;
		char buf[256];
	} req;
	struct {
		uint32_t flags, mask;
	} fl = { flags, 0xffffffff };
	struct rtattr *info, *data, *a;
	char reply[512];
	int fd, idx = if_nametoindex(ifname);
	uint32_t phys = if_nametoindex(PHYS);
	ssize_t len;

	if (!idx || !phys) {
		perror(idx ? PHYS : ifname);
		return 1;
	}
	memset(&req, 0, sizeof(req));
	req.n.nlmsg_len = NLMSG_LENGTH(sizeof(req.i));
	req.n.nlmsg_type = RTM_NEWLINK;
	req.n.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
	req.i.ifi_family = AF_UNSPEC;
	req.i.ifi_index = idx;

#define TAIL ((struct rtattr *)((char *)&req + NLMSG_ALIGN(req.n.nlmsg_len)))
#define ADD(type, ptr, size)                                               \
	do {                                                               \
		a = TAIL;                                                  \
		a->rta_type = (type);                                      \
		a->rta_len = RTA_LENGTH(size);                             \
		if (size)                                                  \
			memcpy(RTA_DATA(a), (ptr), (size));                \
		req.n.nlmsg_len = NLMSG_ALIGN(req.n.nlmsg_len) + RTA_ALIGN(a->rta_len); \
	} while (0)

	ADD(IFLA_LINK, &phys, sizeof(phys)); /* must be there: see the top */
	info = TAIL;
	ADD(IFLA_LINKINFO, "", 0);
	ADD(IFLA_INFO_KIND, "rmnet", 6);
	data = TAIL;
	ADD(IFLA_INFO_DATA, "", 0);
	ADD(RMNET_IFLA_FLAGS, &fl, sizeof(fl));
	data->rta_len = (char *)TAIL - (char *)data;
	info->rta_len = (char *)TAIL - (char *)info;

	fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);
	if (fd < 0 || send(fd, &req, req.n.nlmsg_len, 0) < 0) {
		perror("netlink");
		return 1;
	}
	len = recv(fd, reply, sizeof(reply), 0);
	close(fd);
	if (len >= (ssize_t)NLMSG_LENGTH(sizeof(struct nlmsgerr))) {
		struct nlmsgerr *err = NLMSG_DATA((struct nlmsghdr *)reply);

		/* Some kernels refuse IFLA_LINK in do_setlink(), after
		 * changelink has applied the flags. */
		if (err->error && err->error != -EOPNOTSUPP) {
			errno = -err->error;
			perror("set rmnet flags");
			return 1;
		}
	}
	printf("%s: rmnet flags 0x%x\n", ifname, flags);
	return 0;
}

/* The rmnet mux id of IFNAME, from RTM_GETLINK's IFLA_LINKINFO. */
static int get_mux_id(const char *ifname, uint32_t *mux_id)
{
	struct {
		struct nlmsghdr n;
		struct ifinfomsg i;
	} req;
	char reply[4096];
	struct nlmsghdr *nh = (struct nlmsghdr *)reply;
	struct rtattr *a, *b, *c;
	int fd, alen, blen, clen;
	ssize_t len;

	memset(&req, 0, sizeof(req));
	req.n.nlmsg_len = NLMSG_LENGTH(sizeof(req.i));
	req.n.nlmsg_type = RTM_GETLINK;
	req.n.nlmsg_flags = NLM_F_REQUEST;
	req.i.ifi_family = AF_UNSPEC;
	req.i.ifi_index = if_nametoindex(ifname);
	if (!req.i.ifi_index) {
		perror(ifname);
		return 1;
	}
	fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
	if (fd < 0 || send(fd, &req, req.n.nlmsg_len, 0) < 0) {
		perror("netlink");
		if (fd >= 0)
			close(fd);
		return 1;
	}
	len = recv(fd, reply, sizeof(reply), 0);
	close(fd);
	if (len < 0 || !NLMSG_OK(nh, (size_t)len) || nh->nlmsg_type != RTM_NEWLINK) {
		fprintf(stderr, "%s: no link info\n", ifname);
		return 1;
	}
	alen = IFLA_PAYLOAD(nh);
	for (a = IFLA_RTA(NLMSG_DATA(nh)); RTA_OK(a, alen); a = RTA_NEXT(a, alen)) {
		if (a->rta_type != IFLA_LINKINFO)
			continue;
		blen = RTA_PAYLOAD(a);
		for (b = RTA_DATA(a); RTA_OK(b, blen); b = RTA_NEXT(b, blen)) {
			if (b->rta_type != IFLA_INFO_DATA)
				continue;
			clen = RTA_PAYLOAD(b);
			for (c = RTA_DATA(b); RTA_OK(c, clen); c = RTA_NEXT(c, clen))
				if (c->rta_type == RMNET_IFLA_MUX_ID &&
				    RTA_PAYLOAD(c) >= sizeof(uint16_t)) {
					*mux_id = *(uint16_t *)RTA_DATA(c);
					return 0;
				}
		}
	}
	fprintf(stderr, "%s: no rmnet mux id\n", ifname);
	return 1;
}

static int link_up(const char *ifname, uint32_t mux_id, uint32_t flags)
{
	struct rmnet_ioctl_extended_s e;
	int rc = 0;

	memset(&e, 0, sizeof(e));
	e.extended_ioctl = RMNET_IOCTL_ADD_MUX_CHANNEL;
	e.u.rmnet_mux_val.mux_id = mux_id;
	snprintf(e.u.rmnet_mux_val.vchannel_name, IFNAMSIZ, "%s", ifname);
	if (ext(&e) && errno != EEXIST && errno != EBUSY) {
		perror("add mux channel");
		rc = 1;
	} else {
		printf("%s: mux channel %u\n", ifname, mux_id);
	}
	return set_flags(ifname, flags) | rc;
}

int main(int argc, char **argv)
{
	sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (sock < 0) {
		perror("socket");
		return 1;
	}
	if (argc == 2 && !strcmp(argv[1], "query"))
		return query();
	if (argc == 2 && !strcmp(argv[1], "init"))
		return init();
	if (argc >= 3 && argc <= 5 && !strcmp(argv[1], "link")) {
		uint32_t mux;

		if (argc == 3) {
			if (get_mux_id(argv[2], &mux))
				return 1;
		} else {
			mux = strtoul(argv[3], NULL, 0);
		}
		return link_up(argv[2], mux, argc == 5 ?
			       strtoul(argv[4], NULL, 0) : LINK_FLAGS);
	}
	fprintf(stderr, "usage: pa2q-ipa query | init | link IFNAME [MUXID [FLAGS]]\n");
	return 2;
}
