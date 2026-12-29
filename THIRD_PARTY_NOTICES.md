# Third-party notices

EuroFriend Lem is distributed under the MIT License (see `LICENSE`).
It bundles or builds on the following third-party works, which keep their
own licenses.

## Lem the Shapeshifter — Singing Corpus

- **Data:** singing recordings and phone annotations by **wik_wav**,
  licensed under **CC BY 4.0**
  (<https://creativecommons.org/licenses/by/4.0/>).
- **Character / voicebank:** "Lem", "澪夢レム", "Lem the Shapeshifter" and the
  voicebank are covered by the **Lem Voicebank Terms of Use**
  (<https://wik-wav.neocities.org/lem-voicebank-tos>). The published version
  of those terms always applies; the copy shipped with the corpus is included
  with the assets for convenience.
- **What is included:** the `units_phascogale.vxb` unit bank and the
  `phascogale_wavs/` takes derived from the Phascogale voice of the corpus.
- **Changes:** the source recordings were converted to a compact unit bank
  (phone boundaries, pitch, loudness, MFCC edges), selected and concatenated
  by the synthesizer; pitch, timing, envelope, EQ and mixing are applied by
  this software. The full corpus, including other voices and metadata, is not
  part of this repository or its release assets.
- **Where the terms live:** the complete corpus `LICENSE` and `README.md` are
  placed in `EuroFriendLem.vst3/Contents/Resources/assets/` inside the
  plug-in bundle and in the `lem-phascogale-assets-*.zip` archive.
- **Restrictions to keep in mind:** commercial use is permitted; use in
  projects involving NFTs or cryptocurrency is not; the voicebank name must
  be attributed as written above, and the content rules of the Voicebank
  Terms apply to works presented as Lem.

## CMU Pronouncing Dictionary

`data/cmudict.dict` is the CMU Pronouncing Dictionary:

> Copyright (C) 1993-2015 Carnegie Mellon University. All rights reserved.

It is distributed under a BSD-style license; the full text is in
`data/CMUDICT_LICENSE.txt`.

## WORLD vocoder

`third_party/world/` contains WORLD by M. Morise
(<https://github.com/mmorise/World>), distributed under a modified BSD
license. The full text is in `third_party/world/LICENSE.txt`.

## VST 3 SDK and VSTGUI

`third_party/vst3sdk/` is a git submodule pointing to the official
Steinberg VST 3 SDK. It is distributed under the MIT License:

> Copyright (c) 2026, Steinberg Media Technologies GmbH

The full text is in `third_party/vst3sdk/LICENSE.txt`. "VST" is a trademark
of Steinberg Media Technologies GmbH; use of the name follows Steinberg's
trademark rules.
