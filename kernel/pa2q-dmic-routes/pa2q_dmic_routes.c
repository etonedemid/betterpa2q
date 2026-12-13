// SPDX-License-Identifier: GPL-2.0
/*
 * pa2q_dmic_routes: give the Galaxy S25+ sound card the digital-mic routes
 * its device tree asks for.
 *
 * soc:spf_core_platform:sound carries qcom,audio-routing
 *   TX DMICn <- Digital Micn, VA DMICn <- Digital Micn, Digital Micn <- VA MIC BIAS
 * (n = 0..5; this phone has no WCD codec, qcom,wcd-disabled, only DMICs on the
 * TX/VA macros). The card here only registers once pmos-audio-card.sh has run
 * the machine driver past qcom,max_defer_count, and in that registration the
 * routes never get added: the "Digital Mic" widgets exist on lpass-cdc but
 * have no paths, so DAPM never powers TX DMIC -> DEC -> TX_AIF1, the codec DMA
 * delivers nothing and every capture read times out on the DSP side
 * (graph_read -131). Adding the same routes once the card is up fixes that.
 *
 * Built against GKI android15-6.6 headers (struct layouts are KMI-frozen) with
 * CRCs taken from the stock vendor modules (build.sh). Load once per boot,
 * after the card is registered; loading it twice adds the paths twice.
 */
#include <linux/device.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <sound/soc.h>
#include <sound/soc-dapm.h>

#define LPASS_CDC_DEV "soc:spf_core_platform:lpass-cdc"

static const char *const routes[][2] = {
	{ "TX DMIC0", "Digital Mic0" }, { "TX DMIC1", "Digital Mic1" },
	{ "TX DMIC2", "Digital Mic2" }, { "TX DMIC3", "Digital Mic3" },
	{ "TX DMIC4", "Digital Mic4" }, { "TX DMIC5", "Digital Mic5" },
	{ "VA DMIC0", "Digital Mic0" }, { "VA DMIC1", "Digital Mic1" },
	{ "VA DMIC2", "Digital Mic2" }, { "VA DMIC3", "Digital Mic3" },
	{ "VA DMIC4", "Digital Mic4" }, { "VA DMIC5", "Digital Mic5" },
	{ "Digital Mic0", "VA MIC BIAS" }, { "Digital Mic1", "VA MIC BIAS" },
	{ "Digital Mic2", "VA MIC BIAS" }, { "Digital Mic3", "VA MIC BIAS" },
	{ "Digital Mic4", "VA MIC BIAS" }, { "Digital Mic5", "VA MIC BIAS" },
};

static int __init pa2q_dmic_routes_init(void)
{
	struct snd_soc_dapm_context *dapm;
	struct snd_soc_component *comp;
	struct device *dev;
	int i, added = 0;

	dev = bus_find_device_by_name(&platform_bus_type, NULL, LPASS_CDC_DEV);
	if (!dev) {
		pr_err("pa2q_dmic_routes: no %s\n", LPASS_CDC_DEV);
		return -ENODEV;
	}
	comp = snd_soc_lookup_component(dev, NULL);
	put_device(dev);
	if (!comp || !comp->card) {
		pr_err("pa2q_dmic_routes: lpass-cdc is not on a registered card\n");
		return -ENODEV;
	}
	dapm = snd_soc_component_get_dapm(comp);

	for (i = 0; i < ARRAY_SIZE(routes); i++) {
		struct snd_soc_dapm_route r = {
			.sink = routes[i][0],
			.source = routes[i][1],
		};

		/* one at a time: a missing widget only skips its own route */
		if (snd_soc_dapm_add_routes(dapm, &r, 1) == 0)
			added++;
		else
			pr_warn("pa2q_dmic_routes: %s <- %s not added\n", r.sink, r.source);
	}
	snd_soc_dapm_sync(dapm);
	pr_info("pa2q_dmic_routes: added %d of %zu DMIC routes\n", added, ARRAY_SIZE(routes));
	return 0;
}
module_init(pa2q_dmic_routes_init);

MODULE_DESCRIPTION("Galaxy S25+ (pa2q): add the DT's digital-mic DAPM routes");
MODULE_LICENSE("GPL");
