// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <sound/soc.h>

/*
 * The TAC5242's mode pins fix it as an I2S target with two 32-bit slots.
 * Playback supports 16- and 24-bit samples. Capture stays at 16 bits.
 */
static struct snd_soc_dai_driver passport_tac5242_dai = {
	.name = "tac5242-hw-i2s",
	.playback = {
		.stream_name = "Headphone Playback",
		.channels_min = 2,
		.channels_max = 2,
		.rates = SNDRV_PCM_RATE_8000_192000,
		.formats = SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S24_LE,
	},
	.capture = {
		.stream_name = "Microphone Capture",
		.channels_min = 2,
		.channels_max = 2,
		.rates = SNDRV_PCM_RATE_8000_192000,
		.formats = SNDRV_PCM_FMTBIT_S16_LE,
	},
};

static const struct snd_soc_component_driver passport_tac5242_component = {
	.name = "passport-tac5242",
};

static int passport_tac5242_probe(struct platform_device *pdev)
{
	return devm_snd_soc_register_component(&pdev->dev,
					     &passport_tac5242_component,
					     &passport_tac5242_dai, 1);
}

static const struct of_device_id passport_tac5242_of_match[] = {
	{ .compatible = "ti,tac5242" },
	{ }
};
MODULE_DEVICE_TABLE(of, passport_tac5242_of_match);

static struct platform_driver passport_tac5242_driver = {
	.probe = passport_tac5242_probe,
	.driver = {
		.name = "passport-tac5242",
		.of_match_table = passport_tac5242_of_match,
	},
};
module_platform_driver(passport_tac5242_driver);

MODULE_DESCRIPTION("Hardware-strapped TAC5242 I2S codec for Passport");
MODULE_LICENSE("GPL");
