# Wikipe-tan companion artwork licence

Character: **Wikipe-tan** (ウィキペたん), the Wikipedia mascot.

| | |
|---|---|
| Author | Kasuga~commonswiki |
| Source | https://commons.wikimedia.org/wiki/File:Wikipe-tan_full_length.png |
| Original file | Wikipe-tan_full_length.png, 1110 x 2100 px, PNG with transparency |
| Licence | **Creative Commons Attribution-ShareAlike 3.0 Unported (CC BY-SA 3.0)** |
| Licence deed | https://creativecommons.org/licenses/by-sa/3.0/ |
| Licence text | https://creativecommons.org/licenses/by-sa/3.0/legalcode |
| Local source copy | `assets/source/companion/wikipe-tan.png` (unmodified original, sha256 5dbe4625375f49fb40a90c71834608c87d6eb75047be4a3a29d55ea29c9ff522) |

## Attribution

"Wikipe-tan by Kasuga~commonswiki, CC BY-SA 3.0, via Wikimedia Commons
(https://commons.wikimedia.org/wiki/File:Wikipe-tan_full_length.png);
cropped, downscaled and re-coloured for AI Passport."

## Modifications for AI Passport

The companion artwork used by the home screen is a derivative of the source
file above. The modifications are:

1. cropped from the full-body illustration to a head-to-waist portrait
   (source pixels x 9..1091, y 23..1060);
2. downscaled to a 150 x 144 design canvas;
3. separated into flat colour regions (hair, skin, navy dress, warm-white
   apron/ruffles, grey puzzle ornaments, eye sclera, iris) that are stored as
   one-bit-A4 alpha masks and tinted at draw time by the firmware;
4. eye, eyelid, mouth and blush patches redrawn for the idle / blink /
   thinking / talking expression states;
5. nothing else about the character design was changed.

The generated file `components/ui/presentation/src/ui_companion_art.inc` is a
derivative work of the illustration and is distributed under **CC BY-SA 3.0**.
The generator `tools/gen_companion_art.py` reproduces it from the checked-in
source copy. The rest of the AI Passport firmware is not covered by this
licence.
