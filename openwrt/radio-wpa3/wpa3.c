/*
 * WPA3 (SAE) for the access point in the 160 MHz radio firmware, GT-AC2900
 * 10.10.122.20 for the BCM4366c0. build.py compiles this file, puts it into an
 * unused gap of the firmware and points the firmware's functions at it.
 *
 * The firmware knows WPA2 only. SAE itself runs in hostapd on the router, so
 * the firmware only has to pass authentication frames up and down, offer the
 * SAE key type in its beacons, and accept stations that ask for it. The way
 * it is done follows firmware 10.10.131.116 for the same chip, which has WPA3.
 *
 * Addresses below 0x200000 are functions in the ROM of the chip, those above
 * are functions of this firmware. Structure offsets were read from both.
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef signed char s8;

#define FN(ret, addr, ...)	((ret (*)(__VA_ARGS__))((addr) | 1))
#define U8(p, o)		(*(volatile u8 *)((u8 *)(p) + (o)))
#define S8(p, o)		(*(volatile s8 *)((u8 *)(p) + (o)))
#define U32(p, o)		(*(volatile u32 *)((u8 *)(p) + (o)))
#define PTR(p, o)		(*(void * volatile *)((u8 *)(p) + (o)))

/* ROM */
#define rom_memcpy		FN(void *, 0x45d8, void *, const void *, u32)
#define rom_memcmp		FN(int, 0x45b4, const void *, const void *, u32)
#define rom_mac_event		FN(void, 0x24310, void *, void *, u32, const void *, u32, u32, u32, const void *, u32)
#define rom_mgmt_alloc		FN(void *, 0x288f0, void *, u32, const void *, const void *, const void *, u32, void **)
#define rom_mgmt_send		FN(int, 0x2b870, void *, void *, void *, void *)
#define rom_scb_clear_state	FN(void, 0x7bf30, void *, u32)
#define rom_scb_set_state	FN(void, 0x7c5dc, void *, u32)
#define rom_scb_authenticated	FN(void, 0x7c634, void *, u32, int)
#define rom_scb_get		FN(void *, 0x7cbc4, void *, void *, const void *)

/* Firmware */
#define fw_scb_cleanup		FN(void, 0x2309f8, void *, void *)
#define fw_cfg_from_wlcif	FN(void *, 0x2487c4, void *, void *)
#define fw_scb_free		FN(void, 0x26f4d6, void *, void *)
#define fw_scb_find		FN(void *, 0x26f6cc, void *, void *, const void *)
#define fw_module_register	FN(int, 0x2f98d8, void *, const void *, const char *, void *, void *, u32, u32, u32, const void *, void *)
#define fw_iem_add_build_fn	FN(int, 0x2fedcc, void *, u32, u32, void *, void *, void *)

/* The originals of the functions build.py redirects, entry.S */
extern u8 *orig_rsn_build(void *wlc, void *cfg, u8 *buf, int len);
extern int orig_rsn_parse(void *wlc, void *cfg, u8 *ie, void *scb);
extern int orig_ap_auth(void *ap, void *cfg, u8 *hdr, u8 *body, u32 len, void *wrxh, u32 shpre, void *rxh);
extern int orig_ioctl(void *wlc, u32 cmd, void *arg, int len, void *wlcif);

/* wlc */
#define WLC_BSSCFGS		0x2b8
#define WLC_SCAN		0x2c4
#define WLC_IEM			0x650
#define MAX_BSSCFG		8

/* bsscfg */
#define CFG_UP			4
#define CFG_AP			6
#define CFG_WLCIF		0xc
#define CFG_IDX			0x44
#define CFG_WPA_AUTH		0x5c
#define CFG_BSSID		0x70
#define CFG_ADDR		0x76
#define CFG_MFP			0x32c

/* station */
#define SCB_AUTH_ALG		0xda
#define SCB_STATE_AUTH		1
#define SCB_STATE_PENDING	4

#define WPA2_AUTH_PSK		0x80
#define WPA3_AUTH_SAE		0x40000
#define MFP_CAPABLE		0x20
#define MFP_REQUIRED		0x40

#define AKM_PSK			2
#define AKM_PSK_SHA256		6
#define AKM_SAE			8
#define CIPHER_BIP		6

#define AUTH_SAE		3
#define EVENT_AUTH		3
#define IE_RSN			0x30
#define IE_RSNX			0xf4

#define CMD_SCB_AUTHENTICATE	325
#define CMD_SCB_ASSOCIATE	327

#define ERR_BADARG		-2
#define ERR_TOOSHORT		-14
#define ERR_NOTFOUND		-30
#define ERR_NOMEM		-27
#define ERR_UNSUPPORTED		-23

static const u8 oui[3] = { 0x00, 0x0f, 0xac };

static u16 le16(const u8 *p)
{
	return p[0] | p[1] << 8;
}

/*
 * Position of the key type list of an RSN element: ie[pos] is its count,
 * 0 if the element has none.
 */
static u32 akm_pos(const u8 *ie)
{
	u32 end = ie[1] + 2, pos;

	if (end < 10)
		return 0;
	pos = 10 + 4 * le16(ie + 8);
	if (pos + 6 > end || pos + 2 + 4 * le16(ie + pos) > end)
		return 0;
	return pos;
}

/* Put a suite into the element at p, moving what is behind it up to end. */
static u8 *insert_suite(u8 *p, u8 *end, u8 type)
{
	u8 *q;

	for (q = end; q-- > p; )
		q[4] = q[0];
	p[0] = oui[0];
	p[1] = oui[1];
	p[2] = oui[2];
	p[3] = type;
	return end + 4;
}

/*
 * The RSN element of beacons and probe responses. The firmware builds it for
 * WPA2-PSK, then SAE goes behind the WPA2 key type, or in its place when the
 * network is WPA3 only. The element must be the same as the one of hostapd,
 * which stations compare in the key handshake: that one always names the group
 * management cipher, while the firmware can end with the empty PMKID count.
 */
u8 *wpa3_rsn_build(void *wlc, void *cfg, u8 *buf, int len)
{
	u32 auth = U32(cfg, CFG_WPA_AUTH), pos;
	u8 *end, *akm;

	if (!(auth & WPA3_AUTH_SAE))
		return orig_rsn_build(wlc, cfg, buf, len);

	U32(cfg, CFG_MFP) |= MFP_CAPABLE;
	U32(cfg, CFG_WPA_AUTH) = (auth & ~WPA3_AUTH_SAE) | WPA2_AUTH_PSK;
	end = orig_rsn_build(wlc, cfg, buf, len);
	U32(cfg, CFG_WPA_AUTH) = auth;

	if (end <= buf || buf[0] != IE_RSN)
		return end;
	pos = akm_pos(buf);
	if (!pos || end - buf + 8 > len)
		return end;
	akm = buf + pos;

	if (auth & ~WPA3_AUTH_SAE) {
		end = insert_suite(akm + 2 + 4 * akm[0], end, AKM_SAE);
		akm[0]++;
	} else {
		akm[5] = AKM_SAE;
	}
	if (end == akm + 2 + 4 * akm[0] + 4)
		end = insert_suite(end, end, CIPHER_BIP);
	buf[1] = end - buf - 2;
	return end;
}

/*
 * The RSN element of a station that associates. A station that asks for SAE is
 * shown to the firmware as a WPA2-PSK one: the difference is in the key, which
 * hostapd handles. SAE needs protected management frames. The element goes
 * back to what it was, because hostapd gets a copy of it later.
 */
int wpa3_rsn_parse(void *wlc, void *cfg, u8 *ie, void *scb)
{
	u32 auth = U32(cfg, CFG_WPA_AUTH), pos, caps;
	int err;

	if (!(auth & WPA3_AUTH_SAE))
		return orig_rsn_parse(wlc, cfg, ie, scb);

	pos = akm_pos(ie);
	if (!pos || ie[pos] != 1 || ie[pos + 1] || ie[pos + 5] != AKM_SAE ||
	    rom_memcmp(ie + pos + 2, oui, 3)) {
		U32(cfg, CFG_WPA_AUTH) = auth & ~WPA3_AUTH_SAE;
		err = orig_rsn_parse(wlc, cfg, ie, scb);
		U32(cfg, CFG_WPA_AUTH) = auth;
		return err;
	}

	caps = pos + 6;
	if (caps > ie[1] || !(ie[caps] & 0x80))
		return 31;	/* robust management frame policy violation */

	ie[pos + 5] = U32(cfg, CFG_MFP) & MFP_REQUIRED ? AKM_PSK_SHA256 : AKM_PSK;
	U32(cfg, CFG_WPA_AUTH) = (auth & ~WPA3_AUTH_SAE) | WPA2_AUTH_PSK;
	err = orig_rsn_parse(wlc, cfg, ie, scb);
	U32(cfg, CFG_WPA_AUTH) = auth;
	ie[pos + 5] = AKM_SAE;
	return err;
}

/* An authentication frame for the access point: SAE goes to hostapd. */
int wpa3_ap_auth(void *ap, void *cfg, u8 *hdr, u8 *body, u32 len, void *wrxh,
		 u32 shpre, void *rxh)
{
	void *wlc = PTR(ap, 0x2c), *scb, *other;
	void **cfgs;
	u8 *ea = hdr + 10;
	u32 seq;

	if (len < 6 || (hdr[1] & 0x40) || le16(body) != AUTH_SAE)
		return orig_ap_auth(ap, cfg, hdr, body, len, wrxh, shpre, rxh);

	seq = le16(body + 2);
	if (!U8(cfg, CFG_AP) || !U8(cfg, CFG_UP) || (U8(wlc, WLC_SCAN) & 2) ||
	    !(U32(cfg, CFG_WPA_AUTH) & WPA3_AUTH_SAE) || (ea[0] & 1) ||
	    seq < 1 || seq > 2)
		return 0;

	if (seq == 1) {
		cfgs = PTR(wlc, WLC_BSSCFGS);
		for (u32 i = 0; i < MAX_BSSCFG; i++) {
			if (!cfgs[i])
				continue;
			other = fw_scb_find(wlc, cfgs[i], ea);
			if (other)
				fw_scb_free(wlc, other);
		}
		scb = rom_scb_get(wlc, cfg, ea);
		if (!scb)
			return 0;
		fw_scb_cleanup(wlc, scb);
	} else {
		scb = fw_scb_find(wlc, cfg, ea);
		if (!scb)
			return 0;
	}
	U8(scb, SCB_AUTH_ALG) = AUTH_SAE;
	rom_scb_set_state(scb, SCB_STATE_PENDING);
	rom_mac_event(wlc, cfg, EVENT_AUTH, ea, 0, 0, AUTH_SAE, body, len);
	return 0;
}

/* The answer of hostapd, a whole authentication frame. */
static int send_auth(void *wlc, void *cfg, const u8 *frame, u32 len)
{
	void *scb, *pkt, *body;

	if (!cfg || !frame || !U8(cfg, CFG_AP))
		return ERR_BADARG;
	if (len < 30)
		return ERR_TOOSHORT;
	scb = fw_scb_find(wlc, cfg, frame + 4);
	if (!scb)
		return ERR_NOTFOUND;
	len -= 24;
	pkt = rom_mgmt_alloc(wlc, 0xb0, frame + 4, (u8 *)cfg + CFG_ADDR,
			     (u8 *)cfg + CFG_BSSID, len, &body);
	if (!pkt)
		return ERR_NOMEM;
	rom_memcpy(body, frame + 24, len);
	rom_mgmt_send(wlc, pkt, PTR(PTR(cfg, CFG_WLCIF), 0xc), scb);

	if (le16(frame + 24) == AUTH_SAE && le16(frame + 26) == 2 &&
	    !le16(frame + 28)) {
		rom_scb_clear_state(scb, SCB_STATE_PENDING);
		rom_scb_set_state(scb, SCB_STATE_AUTH);
		rom_scb_authenticated(scb, SCB_STATE_AUTH, S8(cfg, CFG_IDX));
	}
	return 0;
}

int wpa3_ioctl(void *wlc, u32 cmd, void *arg, int len, void *wlcif)
{
	if (cmd == CMD_SCB_AUTHENTICATE)
		return send_auth(wlc, fw_cfg_from_wlcif(wlc, wlcif), arg, len);
	/* This firmware answers the association itself. */
	if (cmd == CMD_SCB_ASSOCIATE)
		return 0;
	return orig_ioctl(wlc, cmd, arg, len, wlcif);
}

/*
 * The RSN extension element, which says that hostapd takes SAE hash-to-element.
 * The host hands it over through the rsnxe iovar, empty to remove it.
 */
static struct rsnxe {
	void *cfg;
	u8 ie[8];
} rsnxe[MAX_BSSCFG];

static struct rsnxe *rsnxe_find(void *cfg)
{
	for (u32 i = 0; i < MAX_BSSCFG; i++)
		if (rsnxe[i].cfg == cfg)
			return &rsnxe[i];
	return 0;
}

static u32 rsnxe_len(void *ctx, void **data)
{
	struct rsnxe *r = rsnxe_find(data[1]);

	(void)ctx;
	return r && data[1] && (U32(data[1], CFG_WPA_AUTH) & WPA3_AUTH_SAE) ?
		r->ie[1] + 2 : 0;
}

static int rsnxe_build(void *ctx, void **data)
{
	u32 len = rsnxe_len(ctx, data);

	if (len)
		rom_memcpy(data[6], rsnxe_find(data[1])->ie, len);
	return 0;
}

#define IOV_RSNXE		2

static int rsnxe_iovar(void **akm, const void *vi, u32 action, const char *name,
		       const u8 *p, u32 plen, void *a, u32 alen, u32 vsize,
		       void *wlcif)
{
	void *cfg = fw_cfg_from_wlcif(akm[0], wlcif);
	struct rsnxe *r;

	if (action != IOV_RSNXE * 2 + 1)
		return ERR_UNSUPPORTED;
	if (!cfg)
		return ERR_BADARG;
	r = rsnxe_find(cfg);
	if (!plen) {
		if (r)
			r->cfg = 0;
		return 0;
	}
	if (plen < 3 || plen > sizeof(r->ie) || p[0] != IE_RSNX || p[1] != plen - 2)
		return ERR_BADARG;
	if (!r)
		r = rsnxe_find(0);
	if (!r)
		return ERR_NOMEM;
	rom_memcpy(r->ie, p, plen);
	r->cfg = cfg;
	return 0;
}

static const struct {
	const char *name;
	u16 id, flags;
	u16 type, minlen;
} rsnxe_iovars[2] = {
	{ "rsnxe", IOV_RSNXE, 0x4000, 8, 0 },
	{ 0, 0, 0, 0, 0 },
};

/* Called in place of the registration of the key type module at start. */
int wpa3_akm_register(void *pub, const void *iovars, const char *name, void **akm,
		      void *ioctl, u32 b, u32 c, u32 d)
{
	/* 0x120: beacons and probe responses. No RSNXE is not fatal. */
	fw_iem_add_build_fn(PTR(akm[0], WLC_IEM), 0x120, IE_RSNX, rsnxe_len,
			    rsnxe_build, akm);
	return fw_module_register(pub, iovars, name, akm, ioctl, b, c, d,
				  rsnxe_iovars, rsnxe_iovar);
}

/* The last word of the capabilities list, in place of "cptlv-%d ". The driver looks for "sae " with a space or the end of the text
 * behind it, so another word must not follow. */
const char wpa3_cap[] __attribute__((used)) = "cptlv-%d sae ";

/*
 * Order of the elements in probe responses and in beacons, lists that are in
 * ROM without 244 (RSNXE); as in firmware 10.10.131.116.
 */
const u8 wpa3_probe_tags[51] __attribute__((used)) = {
	0, 1, 2, 3, 4, 6, 7, 8, 9, 32, 37, 40, 41, 35, 42, 50, 48, 11, 12, 66,
	71, 70, 51, 63, 64, 67, 54, 58, 60, 59, 45, 61, 72, 74, 127, 89, 97, 69,
	98, 107, 108, 111, 112, 191, 192, 195, 196, 199, 68, 244, 221
};
const u8 wpa3_beacon_tags[52] __attribute__((used)) = {
	0, 1, 2, 3, 4, 6, 5, 7, 8, 9, 32, 37, 40, 41, 35, 42, 50, 48, 11, 12, 46,
	51, 63, 64, 67, 66, 71, 70, 54, 58, 60, 59, 45, 61, 72, 74, 127, 86, 89,
	69, 107, 108, 111, 112, 191, 192, 195, 196, 199, 68, 244, 221
};
