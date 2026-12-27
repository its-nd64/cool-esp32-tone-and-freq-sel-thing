# ESP32 wideband tone generator

A classic ESP32 outputs a continuous carrier from 1804 to 2910 MHz, well beyond
the Wi-Fi band, using undocumented PHY functions and registers.

> Experimental. The limits come from one board and will vary with chip,
> temperature and supply.

## Usage

Serial, 115200 baud. Needs an ESP-IDF 5 based Arduino core (3.x).

| Command     | Action                               |
|-------------|--------------------------------------|
| `f <MHz>`   | Tune, 1804 to 2910, decimals allowed |
| `a <0-123>` | Tone attenuation, default 123        |
| `?`         | Help                                 |

## How the range was extended

**1. Start a tone and hold the PHY.** The RF test functions start a carrier.
PLL tracking is then switched off and the channel forced, so the PHY does not
retune behind our back.

**2. Leave the channel table.** From 2400 to 2483.5 MHz the normal table
calibration is used. Elsewhere we clear bit 7 of block 0x62 reg 0 and call the
ROM function `rom_set_rf_freq_offset`, which calibrates the PLL at other
frequencies.

**3. Go lower with the 5/6 divider.** The VCO covers roughly 2.89 to 3.89 GHz.
The normal output is 0.75 times the VCO, which stops near 2.17 GHz. Setting
bit 4 of block 0x65 reg 0 changes the ratio to 0.625. It is used below 2210 MHz
and reaches about 1.8 GHz.

**4. Squeeze out the last few MHz.** Below 1810 MHz the PLL status flags an
error. Writing `0x8f` to block 0x62 reg 2 cleared it on our board, down to
1804 MHz. The old value is restored before the next calibration.

**5. Set the exact frequency.** The PLL word sits in block 0x63 regs 3, 4, 5:

    f = (word / 65536 + 32) * xtal * ratio

For hops up to 10 MHz, only the changed bytes are written, with no
recalibration.

## Observed limits

- Bottom: carrier seen at 1804 MHz, none at 1803 MHz.
- Top: carrier confirmed up to 2910 MHz. The status flag trips by 2918 MHz.
- Outside 1810 to 2900 MHz the output is marked `stretch`.

These were measured with earlier firmware using a second ESP32 as the receiver.
Output power and spectral purity were not measured.

## Reading the status

`OUT OF RANGE` means block 0x62 reg 7 has bit 4 or 5 set. `ok` does not prove
that the carrier is on frequency, so verify with a receiver.

## Status

The current rewrite has not yet been compiled or tested on hardware.

## Legal

Most of this range is outside the Wi-Fi band. Use a cabled setup with
attenuation or a shielded enclosure, and follow your local radio rules.
