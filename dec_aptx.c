/*
 *			GPAC - Multimedia Framework C SDK
 *
 *  This file is part of GPAC / aptX decoder filter, based on libfreeaptx
 *  (https://github.com/iamthehorker/libfreeaptx, LGPL-2.1-or-later, derived
 *  from the aptX codec of ffmpeg 4.0).
 *
 *  aptX and aptX HD are the Bluetooth A2DP codecs of Audio Processing
 *  Technology: sub-band ADPCM, stereo, at a fixed ratio. One aptX code word
 *  of 4 octets (6 for aptX HD) carries 4 stereo samples; the decoder outputs
 *  them as 24-bit signed integers in both variants.
 *
 *  A .aptx or .aptxhd file is that octet stream and nothing else: no header,
 *  no sample rate, no variant. The filter takes the whole file and decodes it
 *  at once.
 *
 *  - The variant is read from the data: the decoder checks a parity bit in
 *    every code word, and from the start of a stream the wrong variant fails
 *    within a few code words while the right one decodes on. The first
 *    kilobyte is tried both ways; when neither decodes it (a stream cut in
 *    the middle, where the decoder has to resynchronise first) the extension
 *    decides.
 *  - The sample rate cannot be read at all. It defaults to 48000 Hz, the rate
 *    ffmpeg assumes when it reads a raw aptX file, since the player page
 *    cannot pass a filter argument (with= only names modules).
 *
 *  The codec has a latency of 90 samples, which libfreeaptx removes: the
 *  first output sample is the first input sample of the encoder. ffmpeg's
 *  decoder does not, and its output is the same signal 90 samples later.
 *
 *  The output is 24-bit stereo, the precision the codec decodes to.
 */

#include <gpac/filters.h>
#include <gpac/constants.h>
#include <string.h>

#include "freeaptx.h"

/* the parity check rejects the wrong variant within a few code words from
   the start of a stream: 1 KiB is far more than enough */
#define APTXDEC_PROBE_OCTETS 1024
/* one decoded code word: 4 samples, 2 channels, 3 octets */
#define APTXDEC_WORD_OUT (4 * 2 * 3)

typedef struct
{
	/* options */
	u32 sr;

	GF_FilterPid *ipid, *opid;
	/* aptX HD according to the file extension, used when the data does not
	   tell */
	Bool ext_hd;
} GF_APTXDecCtx;

static GF_Err aptxdec_configure_pid(GF_Filter *filter, GF_FilterPid *pid, Bool is_remove)
{
	const GF_PropertyValue *p;
	GF_APTXDecCtx *ctx = (GF_APTXDecCtx *)gf_filter_get_udta(filter);
	if (is_remove)
	{
		if (ctx->opid)
		{
			gf_filter_pid_remove(ctx->opid);
			ctx->opid = NULL;
		}
		ctx->ipid = NULL;
		return GF_OK;
	}
	if (!gf_filter_pid_check_caps(pid))
		return GF_NOT_SUPPORTED;

	/* validated here rather than through an enum: a "|" list in the option
	   table would turn the default into an index, and the filter would
	   receive 0 */
	if ((ctx->sr < 8000) || (ctx->sr > 192000))
	{
		GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[APTXDec] sample rate must be between 8000 and 192000, got %u\n", ctx->sr));
		return GF_BAD_PARAM;
	}

	ctx->ext_hd = GF_FALSE;
	p = gf_filter_pid_get_property(pid, GF_PROP_PID_FILE_EXT);
	if (p && p->value.string && !strcmp(p->value.string, "aptxhd"))
		ctx->ext_hd = GF_TRUE;
	p = gf_filter_pid_get_property(pid, GF_PROP_PID_MIME);
	if (p && p->value.string && strstr(p->value.string, "hd"))
		ctx->ext_hd = GF_TRUE;

	ctx->ipid = pid;
	gf_filter_pid_set_framing_mode(pid, GF_TRUE);

	if (!ctx->opid)
		ctx->opid = gf_filter_pid_new(filter);

	/* both variants decode to 24-bit stereo, and the rate is not in the
	   file: everything is final here, where GPAC resolves the graph */
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STREAM_TYPE, &PROP_UINT(GF_STREAM_AUDIO));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CODECID, &PROP_UINT(GF_CODECID_RAW));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_AUDIO_FORMAT, &PROP_UINT(GF_AUDIO_FMT_S24));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_SAMPLE_RATE, &PROP_UINT(ctx->sr));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_TIMESCALE, &PROP_UINT(ctx->sr));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_NUM_CHANNELS, &PROP_UINT(2));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CHANNEL_LAYOUT, &PROP_LONGUINT(GF_AUDIO_CH_FRONT_LEFT | GF_AUDIO_CH_FRONT_RIGHT));
	return GF_OK;
}

/* octets of the start of the stream that one variant decodes before its
   parity check fails */
static u32 aptxdec_probe(const u8 *data, u32 size, int hd)
{
	u8 out[(APTXDEC_PROBE_OCTETS / 4) * APTXDEC_WORD_OUT];
	size_t written, done;
	struct aptx_context *dec = aptx_init(hd);
	if (!dec)
		return 0;
	if (size > APTXDEC_PROBE_OCTETS)
		size = APTXDEC_PROBE_OCTETS;
	done = aptx_decode(dec, data, size, out, sizeof(out), &written);
	aptx_finish(dec);
	return (u32)done;
}

static GF_Err aptxdec_process(GF_Filter *filter)
{
	GF_FilterPacket *pck;
	const u8 *data;
	u32 size, done = 0, word, slice, as_aptx, as_hd;
	u64 cts = 0, dropped = 0;
	int hd;
	struct aptx_context *dec;
	GF_APTXDecCtx *ctx = (GF_APTXDecCtx *)gf_filter_get_udta(filter);

	pck = gf_filter_pid_get_packet(ctx->ipid);
	if (!pck)
	{
		if (gf_filter_pid_is_eos(ctx->ipid))
		{
			gf_filter_pid_set_eos(ctx->opid);
			return GF_EOS;
		}
		return GF_OK;
	}
	data = gf_filter_pck_get_data(pck, &size);
	if (!data || !size)
	{
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_IO_ERR;
	}

	as_aptx = aptxdec_probe(data, size, 0);
	as_hd = aptxdec_probe(data, size, 1);
	if (as_hd > as_aptx)
		hd = 1;
	else if (as_aptx > as_hd)
		hd = 0;
	else
		hd = ctx->ext_hd ? 1 : 0;
	if ((hd ? GF_TRUE : GF_FALSE) != ctx->ext_hd)
		GF_LOG(GF_LOG_INFO, GF_LOG_CODEC, ("[APTXDec] stream decodes as aptX%s, not as the extension says\n", hd ? " HD" : ""));

	dec = aptx_init(hd);
	if (!dec)
	{
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_OUT_OF_MEM;
	}

	/* the decoder keeps its state between calls, so the file is decoded in
	   slices of about one second, each sent as it comes. The output buffer
	   must hold everything a slice decodes to, plus the code word the
	   decoder may have kept from the previous slice while resynchronising:
	   when it runs out of room, libfreeaptx takes the short decode for a
	   parity failure and drops an octet. */
	word = hd ? 6 : 4;
	slice = (ctx->sr / 4) * word;
	while (done < size)
	{
		u8 *output;
		size_t written = 0, lost = 0, processed;
		int synced;
		u32 n = size - done, capacity;
		GF_FilterPacket *dst_pck;
		if (n > slice)
			n = slice;
		capacity = (n / word + 2) * APTXDEC_WORD_OUT;
		dst_pck = gf_filter_pck_new_alloc(ctx->opid, capacity, &output);
		if (!dst_pck)
		{
			aptx_finish(dec);
			gf_filter_pid_drop_packet(ctx->ipid);
			return GF_OUT_OF_MEM;
		}
		processed = aptx_decode_sync(dec, data + done, n, output, capacity, &written, &synced, &lost);
		dropped += lost;
		if (processed != n)
			GF_LOG(GF_LOG_WARNING, GF_LOG_CODEC, ("[APTXDec] %u octets left undecoded in a slice\n", n - (u32)processed));
		done += n;
		if (!written)
		{
			gf_filter_pck_discard(dst_pck);
			continue;
		}
		gf_filter_pck_truncate(dst_pck, (u32)written);
		gf_filter_pck_set_cts(dst_pck, cts);
		gf_filter_pck_set_duration(dst_pck, (u32)(written / 6));
		gf_filter_pck_set_sap(dst_pck, GF_FILTER_SAP_1);
		gf_filter_pck_send(dst_pck);
		cts += written / 6;
	}
	dropped += aptx_decode_sync_finish(dec);
	aptx_finish(dec);
	gf_filter_pid_drop_packet(ctx->ipid);

	if (dropped)
		GF_LOG(GF_LOG_WARNING, GF_LOG_CODEC, ("[APTXDec] damaged stream: %u octets dropped while resynchronising\n", (u32)dropped));
	if (!cts)
		return GF_NON_COMPLIANT_BITSTREAM;
	gf_filter_pid_set_eos(ctx->opid);
	return GF_EOS;
}

static const GF_FilterCapability APTXDecCaps[] =
	{
		CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_FILE),
		CAP_STRING(GF_CAPS_INPUT, GF_PROP_PID_FILE_EXT, "aptx|aptxhd"),
		CAP_STRING(GF_CAPS_INPUT, GF_PROP_PID_MIME, "audio/aptx|audio/aptx-hd|audio/x-aptx|audio/x-aptx-hd"),
		CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_AUDIO),
		CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_CODECID, GF_CODECID_RAW),
};

#define OFFS(_n) #_n, offsetof(GF_APTXDecCtx, _n)
static const GF_FilterArgs APTXDecArgs[] =
	{
		{OFFS(sr), "sample rate in Hz. Raw aptX does not carry it; 48000 is what ffmpeg assumes, A2DP also uses 44100", GF_PROP_UINT, "48000", NULL, 0},
		{0}};

GF_FilterRegister APTXDecoderRegister = {
	.name = "aptxdec",
	GF_FS_SET_DESCRIPTION("aptX decoder")
		GF_FS_SET_HELP("This filter decodes raw aptX and aptX HD audio (.aptx, .aptxhd), the Bluetooth A2DP codecs, using libfreeaptx, to 24-bit stereo. Raw aptX carries no header: the variant is detected from the data, the sample rate defaults to 48 kHz.")
			.private_size = sizeof(GF_APTXDecCtx),
	.args = APTXDecArgs,
	SETCAPS(APTXDecCaps),
	.configure_pid = aptxdec_configure_pid,
	.process = aptxdec_process,
};

const GF_FilterRegister *EMSCRIPTEN_KEEPALIVE aptxdec_register(GF_FilterSession *session)
{
	return &APTXDecoderRegister;
}

#include "filter_register.h"
__attribute__((constructor))
void register_aptxdec(void) {
    gf_filter_auto_register("aptxdec", aptxdec_register);
}
