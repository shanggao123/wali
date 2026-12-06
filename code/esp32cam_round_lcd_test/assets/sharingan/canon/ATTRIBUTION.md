# Naruto reference diagrams

This firmware uses existing diagrams of Naruto Sharingan patterns, not newly invented patterns or AI-generated variants. These are community vector reproductions hosted on Wikimedia Commons, not official anime production assets.

| Firmware ID | Pattern | Source file | Author |
|---|---|---|---|
|11|One tomoe|[Sharingan simple.svg](https://commons.wikimedia.org/wiki/File:Sharingan_simple.svg)|Ju gatsu mikka|
|12|Two tomoe|[Sharingan double.svg](https://commons.wikimedia.org/wiki/File:Sharingan_double.svg)|Ju gatsu mikka|
|13|Three tomoe|[Sharingan triple.svg](https://commons.wikimedia.org/wiki/File:Sharingan_triple.svg)|Sannita; new version by Ju gatsu mikka|
|14|Itachi Uchiha|[Mangekyou Sharingan Itachi.svg](https://commons.wikimedia.org/wiki/File:Mangekyou_Sharingan_Itachi.svg)|ShounenSuki|
|15|Sasuke Uchiha|[Mangekyou Sharingan Sasuke.svg](https://commons.wikimedia.org/wiki/File:Mangekyou_Sharingan_Sasuke.svg)|ShounenSuki|
|16|Obito Uchiha / Kakashi Hatake|[Mangekyou Sharingan Kakashi.svg](https://commons.wikimedia.org/wiki/File:Mangekyou_Sharingan_Kakashi.svg)|ShounenSuki|
|17|Shisui Uchiha|[Mangekyou Sharingan Shisui.svg](https://commons.wikimedia.org/wiki/File:Mangekyou_Sharingan_Shisui.svg)|ShounenSuki|

License selected for these reproductions and the adapted graphics: [Creative Commons Attribution-ShareAlike 3.0](https://creativecommons.org/licenses/by-sa/3.0/). The source pages contain their license notices and attribution details.

Changes for the robot display: rasterized/resized to 212×212 within a black 240×240 canvas; converted to signed motif distance fields; used with a fixed red iris background and runtime rotation/morph interpolation. Intermediate morphs are animation transitions, not additional canon eye designs. The existing downloaded source files remain here unchanged. Kakashi and Shisui use the Commons-rendered PNG thumbnail of the linked SVG.

Display derivatives `Sharingan_simple_display.svg`, `Sharingan_double_display.svg`, and `Sharingan_triple_display.svg` retain the connecting ring's source radius 90 and stroke width 4, but increase its stroke opacity from 0.3 to 1 so it survives mask conversion and is readable on the LCD. They are prepared by `tools/prepare_canon_display.py`; downloaded originals are unchanged.

The previously generated prototype images in `../source` and `../eyes_240` are archival assets and are not used by this firmware's Sharingan animation.
