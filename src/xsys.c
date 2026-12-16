#include "xsys.h"
#include <hal/video.h>
#include <xboxkrnl/xboxkrnl.h>
#include <windows.h>
#include <nxdk/configsector.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define SMC 0x20             /* system management controller */
#define ADM1032 0x98         /* temperature sensor on 1.0-1.5 boards */
#define REG_BINARY 3
#define REG_DWORD 4

static bool smb_read(UCHAR addr, UCHAR reg, ULONG *v) {
	if (NT_SUCCESS(HalReadSMBusValue(addr, reg, FALSE, v))) return true;
	return NT_SUCCESS(HalReadSMBusValue(addr | 1, reg, FALSE, v));
}

static ULONG ee_dword(ULONG index, ULONG fallback) {
	ULONG type, v = 0;
	if (!NT_SUCCESS(ExQueryNonVolatileSetting(index, &type, &v, sizeof(v), NULL))) return fallback;
	return v;
}

static bool ee_set_dword(ULONG index, ULONG v) {
	return NT_SUCCESS(ExSaveNonVolatileSetting(index, REG_DWORD, &v, sizeof(v)));
}

/* ---- information ---- */

static void read_sensors(XSysInfo *in) {
	ULONG cpu = 0, board = 0, fan = 0;
	in->cpu_temp = in->board_temp = in->fan = -1;
	/* 1.0-1.5: the ADM1032 chip; 1.6 has no such chip and the controller reports instead */
	if (smb_read(ADM1032, 0x01, &cpu) && smb_read(ADM1032, 0x00, &board) && cpu && cpu < 120) {
		in->cpu_temp = cpu;
		in->board_temp = board;
	} else if (smb_read(SMC, 0x09, &cpu) && smb_read(SMC, 0x0A, &board) && cpu && cpu < 120) {
		in->cpu_temp = cpu;
		in->board_temp = board;
	}
	if (smb_read(SMC, 0x10, &fan) && fan <= 50) in->fan = fan * 2;
}

void xsys_read(XSysInfo *in, bool sensors_only) {
	read_sensors(in);
	if (sensors_only) return;

	/* the controller's version tells the board revision */
	char v[4] = "";
	HalWriteSMBusValue(SMC, 0x01, FALSE, 0);
	for (int i = 0; i < 3; i++) { ULONG c = 0; smb_read(SMC, 0x01, &c); v[i] = (c >= 32 && c < 127) ? (char)c : '?'; }
	v[3] = 0;
	const char *rev = !strcmp(v, "P01") ? "1.0" : !strcmp(v, "P05") ? "1.1" :
	                  (!strcmp(v, "P11") || !strcmp(v, "1P1") || !strcmp(v, "11P")) ? "1.2 - 1.5" :
	                  !strcmp(v, "P2L") ? "1.6" : NULL;
	if (rev) snprintf(in->hw, sizeof(in->hw), "%s", rev);
	else snprintf(in->hw, sizeof(in->hw), "Unknown (%s)", v);

	snprintf(in->kernel, sizeof(in->kernel), "%u.%u.%u.%u", XboxKrnlVersion.Major, XboxKrnlVersion.Minor,
	         XboxKrnlVersion.Build, XboxKrnlVersion.Qfe);

	ULONG type;
	char serial[16] = "";
	if (NT_SUCCESS(ExQueryNonVolatileSetting(XC_FACTORY_SERIAL_NUMBER, &type, serial, 12, NULL))) serial[12] = 0;
	snprintf(in->serial, sizeof(in->serial), "%s", serial);

	unsigned char mac[6] = { 0 };
	ExQueryNonVolatileSetting(XC_FACTORY_ETHERNET_ADDR, &type, mac, 6, NULL);
	snprintf(in->mac, sizeof(in->mac), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

	ULONG game = ee_dword(XC_FACTORY_GAME_REGION, 0);
	snprintf(in->region, sizeof(in->region), "%s", game == 1 ? "North America" : game == 2 ? "Japan" : game == 4 ? "Europe / Australia" :
	         game == 0x80000000 ? "Manufacturing" : "Unknown");
	ULONG av = ee_dword(XC_FACTORY_AV_REGION, 0);
	snprintf(in->tv, sizeof(in->tv), "%s", av == 0x00400100 ? "NTSC-M" : av == 0x00400200 ? "NTSC-J" : av == 0x00800300 ? "PAL" :
	         av == 0x00400400 ? "PAL-M" : "Unknown");
	ULONG dvd = ee_dword(XC_DVD_REGION, 0);
	if (dvd) snprintf(in->dvd_region, sizeof(in->dvd_region), "%lu", dvd);
	else snprintf(in->dvd_region, sizeof(in->dvd_region), "None");

	DWORD pack = XVideoGetEncoderSettings() & VIDEO_ADAPTER_MASK;
	const char *p = pack == AV_PACK_HDTV ? "Component (HD)" : pack == AV_PACK_STANDARD ? "Composite" : pack == AV_PACK_SVIDEO ? "S-Video" :
	                pack == AV_PACK_SCART ? "SCART" : pack == AV_PACK_VGA ? "VGA" : pack == AV_PACK_RFU ? "RF" : "None";
	snprintf(in->av_pack, sizeof(in->av_pack), "%s", p);
}

/* ---- fan ---- */

void xsys_set_fan(int percent) {
	if (percent <= 0) { HalWriteSMBusValue(SMC, 0x05, FALSE, 0); return; }   /* back to automatic */
	if (percent > 100) percent = 100;
	HalWriteSMBusValue(SMC, 0x06, FALSE, percent / 2);
	HalWriteSMBusValue(SMC, 0x05, FALSE, 1);
}

/* ---- time zones ---- */

typedef struct { UCHAR month, week, weekday, hour; } TzDate;   /* week 5 = last */
typedef struct { const char *name; LONG bias; const char *std, *dlt; TzDate start, end; } Zone;
#define US { 3, 2, 0, 2 }, { 11, 1, 0, 2 }
#define NONE { 0, 0, 0, 0 }, { 0, 0, 0, 0 }
static const Zone ZONES[] = {
	{ "Hawaii (UTC-10)", 600, "HST", "HDT", NONE },
	{ "Alaska (UTC-9)", 540, "AKST", "AKDT", US },
	{ "Pacific (UTC-8)", 480, "PST", "PDT", US },
	{ "Mountain (UTC-7)", 420, "MST", "MDT", US },
	{ "Arizona (UTC-7)", 420, "MST", "MDT", NONE },
	{ "Central (UTC-6)", 360, "CST", "CDT", US },
	{ "Eastern (UTC-5)", 300, "EST", "EDT", US },
	{ "Atlantic (UTC-4)", 240, "AST", "ADT", US },
	{ "Brazil (UTC-3)", 180, "BRT", "BRST", NONE },
	{ "UTC", 0, "UTC", "UTC", NONE },
	{ "UK and Ireland (UTC+0)", 0, "GMT", "BST", { 3, 5, 0, 1 }, { 10, 5, 0, 2 } },
	{ "Central Europe (UTC+1)", -60, "CET", "CEST", { 3, 5, 0, 2 }, { 10, 5, 0, 3 } },
	{ "Eastern Europe (UTC+2)", -120, "EET", "EEST", { 3, 5, 0, 3 }, { 10, 5, 0, 4 } },
	{ "Moscow (UTC+3)", -180, "MSK", "MSK", NONE },
	{ "India (UTC+5:30)", -330, "IST", "IST", NONE },
	{ "China (UTC+8)", -480, "CST", "CST", NONE },
	{ "Japan and Korea (UTC+9)", -540, "JST", "JST", NONE },
	{ "Brisbane (UTC+10)", -600, "AEST", "AEST", NONE },
	{ "Sydney and Melbourne (UTC+10)", -600, "AEST", "AEDT", { 10, 1, 0, 2 }, { 4, 1, 0, 3 } },
	{ "New Zealand (UTC+12)", -720, "NZST", "NZDT", { 9, 5, 0, 2 }, { 4, 1, 0, 3 } },
};
#define N_ZONES (int)(sizeof(ZONES) / sizeof(ZONES[0]))
const int XSYS_ZONE_COUNT = N_ZONES;
const char *const XSYS_ZONE_NAMES[] = {
	"Hawaii (UTC-10)", "Alaska (UTC-9)", "Pacific (UTC-8)", "Mountain (UTC-7)", "Arizona (UTC-7)", "Central (UTC-6)",
	"Eastern (UTC-5)", "Atlantic (UTC-4)", "Brazil (UTC-3)", "UTC", "UK and Ireland (UTC+0)", "Central Europe (UTC+1)",
	"Eastern Europe (UTC+2)", "Moscow (UTC+3)", "India (UTC+5:30)", "China (UTC+8)", "Japan and Korea (UTC+9)",
	"Brisbane (UTC+10)", "Sydney and Melbourne (UTC+10)", "New Zealand (UTC+12)",
};

bool xsys_set_time_zone(int zone, bool dst) {
	if (zone < 0 || zone >= N_ZONES) return false;
	const Zone *z = &ZONES[zone];
	bool has_dst = z->start.month != 0;
	char std[4] = { 0 }, dlt[4] = { 0 };
	memcpy(std, z->std, strlen(z->std) < 4 ? strlen(z->std) : 4);
	memcpy(dlt, z->dlt, strlen(z->dlt) < 4 ? strlen(z->dlt) : 4);
	LONG std_bias = 0, dlt_bias = has_dst ? -60 : 0;
	bool ok = ee_set_dword(XC_TIMEZONE_BIAS, (ULONG)z->bias);
	ok &= NT_SUCCESS(ExSaveNonVolatileSetting(XC_TZ_STD_NAME, REG_BINARY, std, 4));
	ok &= NT_SUCCESS(ExSaveNonVolatileSetting(XC_TZ_DLT_NAME, REG_BINARY, dlt, 4));
	ok &= NT_SUCCESS(ExSaveNonVolatileSetting(XC_TZ_DLT_DATE, REG_BINARY, (PVOID)&z->start, 4));
	ok &= NT_SUCCESS(ExSaveNonVolatileSetting(XC_TZ_STD_DATE, REG_BINARY, (PVOID)&z->end, 4));
	ok &= ee_set_dword(XC_TZ_STD_BIAS, (ULONG)std_bias);
	ok &= ee_set_dword(XC_TZ_DLT_BIAS, (ULONG)dlt_bias);
	ULONG misc = ee_dword(XC_MISC, 0);
	if (dst && has_dst) misc &= ~XC_MISC_FLAG_DISABLE_DST; else misc |= XC_MISC_FLAG_DISABLE_DST;
	ok &= ee_set_dword(XC_MISC, misc);
	return ok;
}

bool xsys_set_clock(int year, int month, int day, int hour, int minute) {
	/* the clock keeps UTC: work out the current local offset and remove it */
	SYSTEMTIME now;
	GetLocalTime(&now);
	TIME_FIELDS f = { 0 };
	f.Year = now.wYear; f.Month = now.wMonth; f.Day = now.wDay; f.Hour = now.wHour; f.Minute = now.wMinute; f.Second = now.wSecond;
	LARGE_INTEGER local_now, utc_now;
	if (!RtlTimeFieldsToTime(&f, &local_now)) return false;
	KeQuerySystemTime(&utc_now);
	long long offset = local_now.QuadPart - utc_now.QuadPart;
	long long minute_ticks = 60LL * 10000000LL;
	offset = (offset + (offset >= 0 ? minute_ticks / 2 : -minute_ticks / 2)) / minute_ticks * minute_ticks;

	TIME_FIELDS t = { 0 };
	t.Year = year; t.Month = month; t.Day = day; t.Hour = hour; t.Minute = minute;
	LARGE_INTEGER want;
	if (!RtlTimeFieldsToTime(&t, &want)) return false;
	want.QuadPart -= offset;
	return NT_SUCCESS(NtSetSystemTime(&want, NULL));
}

/* ---- console settings ---- */

#define V_WIDESCREEN 0x00010000
#define V_720P       0x00020000
#define V_1080I      0x00040000
#define V_480P       0x00080000
#define V_LETTERBOX  0x00100000
#define A_AC3        0x00010000
#define A_DTS        0x00020000

bool xsys_get_settings(XSettings *s) {
	memset(s, 0, sizeof(*s));
	ULONG v = ee_dword(XC_VIDEO, 0);
	s->hd_modes = (v & V_480P ? XV_480P : 0) | (v & V_720P ? XV_720P : 0) | (v & V_1080I ? XV_1080I : 0);
	s->screen = v & V_WIDESCREEN ? XS_WIDESCREEN : v & V_LETTERBOX ? XS_LETTERBOX : XS_NORMAL;
	ULONG a = ee_dword(XC_AUDIO, 0);
	s->audio = (a & 0xFF) == 1 ? XA_MONO : (a & 0xFF) == 2 ? XA_SURROUND : XA_STEREO;
	s->dolby = a & A_AC3;
	s->dts = a & A_DTS;
	s->language = ee_dword(XC_LANGUAGE, 1);
	LONG bias = (LONG)ee_dword(XC_TIMEZONE_BIAS, 0);
	char std[5] = { 0 };
	ULONG type;
	ExQueryNonVolatileSetting(XC_TZ_STD_NAME, &type, std, 4, NULL);
	s->tz = -1;
	for (int i = 0; i < N_ZONES && s->tz < 0; i++)
		if (ZONES[i].bias == bias && !strncmp(ZONES[i].std, std, 4)) s->tz = i;
	for (int i = 0; i < N_ZONES && s->tz < 0; i++)
		if (ZONES[i].bias == bias) s->tz = i;
	s->dst = !(ee_dword(XC_MISC, 0) & XC_MISC_FLAG_DISABLE_DST);
	return true;
}

bool xsys_set_video(int hd, int screen) {
	ULONG v = ee_dword(XC_VIDEO, 0);
	v &= ~(V_480P | V_720P | V_1080I | V_WIDESCREEN | V_LETTERBOX);
	if (hd & XV_480P) v |= V_480P;
	if (hd & XV_720P) v |= V_720P;
	if (hd & XV_1080I) v |= V_1080I;
	if (screen == XS_WIDESCREEN) v |= V_WIDESCREEN;
	else if (screen == XS_LETTERBOX) v |= V_LETTERBOX;
	return ee_set_dword(XC_VIDEO, v);
}

bool xsys_set_audio(int audio, bool dolby, bool dts) {
	ULONG a = ee_dword(XC_AUDIO, 0);
	a &= ~(0xFFu | A_AC3 | A_DTS);
	a |= audio == XA_MONO ? 1 : audio == XA_SURROUND ? 2 : 0;
	if (dolby) a |= A_AC3;
	if (dts) a |= A_DTS;
	return ee_set_dword(XC_AUDIO, a);
}

bool xsys_set_language(int language) {
	if (language < 1 || language > 9) return false;
	return ee_set_dword(XC_LANGUAGE, language);
}

/* ---- network ---- */

static void ip_str(uint32_t ip, char *out) {
	snprintf(out, 16, "%u.%u.%u.%u", ip & 255, ip >> 8 & 255, ip >> 16 & 255, ip >> 24 & 255);
}

static bool ip_parse(const char *s, uint32_t *ip) {
	unsigned a, b, c, d;
	char extra;
	if (sscanf(s, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4 || a > 255 || b > 255 || c > 255 || d > 255) return false;
	*ip = a | b << 8 | c << 16 | d << 24;
	return true;
}

bool xsys_get_net(XNet *n) {
	memset(n, 0, sizeof(*n));
	nxdk_network_config_sector_t c;
	if (!nxLoadNetworkConfig(&c)) return false;
	n->manual = c.dhcpFlags & NXDK_NETWORK_CONFIG_MANUAL_IP;
	ip_str(c.manual.ip, n->ip);
	ip_str(c.manual.subnetMask, n->mask);
	ip_str(c.manual.defaultGateway, n->gateway);
	ip_str(c.manual.primaryDns, n->dns1);
	ip_str(c.manual.secondaryDns, n->dns2);
	return true;
}

bool xsys_set_net(const XNet *n) {
	nxdk_network_config_sector_t c;
	if (!nxLoadNetworkConfig(&c)) return false;
	if (n->manual) {
		uint32_t ip, mask, gw, d1 = 0, d2 = 0;
		if (!ip_parse(n->ip, &ip) || !ip_parse(n->mask, &mask) || !ip_parse(n->gateway, &gw)) return false;
		ip_parse(n->dns1, &d1);
		ip_parse(n->dns2, &d2);
		c.manual.ip = ip;
		c.manual.subnetMask = mask;
		c.manual.defaultGateway = gw;
		c.manual.primaryDns = d1;
		c.manual.secondaryDns = d2;
		c.dhcpFlags |= NXDK_NETWORK_CONFIG_MANUAL_IP | NXDK_NETWORK_CONFIG_MANUAL_DNS;
	} else {
		c.dhcpFlags &= ~(NXDK_NETWORK_CONFIG_MANUAL_IP | NXDK_NETWORK_CONFIG_MANUAL_DNS);
	}
	return nxSaveNetworkConfig(&c);
}
