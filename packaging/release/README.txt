EuroFriend Lem @VERSION@ — VST3 singing instrument (@PLATFORM@)
===============================================================

EuroFriend Lem sings typed lyrics on MIDI notes: one note per syllable.
It is a 64-bit VST3 instrument with no audio input (stereo output, mono vocal
in both channels) for 64-bit DAWs and VST3 hosts.

Archive contents
----------------
  EuroFriendLem.vst3/        the plug-in and all runtime assets (voice, dictionary, presets)
  README.txt                 this file
  LICENSE                    MIT license for the plug-in code (© 2026 nyannel)
  THIRD_PARTY_NOTICES.md     licenses and attribution for Lem, CMUdict, WORLD, VST3 SDK

Installation
------------
Windows x64 (manual):
  1. Copy the EuroFriendLem.vst3 folder to
       C:\Program Files\Common Files\VST3\
     (all users; administrator rights may be required) or to
       %LOCALAPPDATA%\Programs\Common\VST3\
     (current user only).
  2. Rescan plug-ins in your VST3 host / DAW.

Windows x64 (installer):
  Use EuroFriendLem-Setup-@VERSION@-x64.exe from Releases; it offers
  installation for all users or for the current user.

Linux x64:
  1. Copy EuroFriendLem.vst3 to ~/.vst3/
     (or to /usr/lib/vst3/ for all users).
  2. Rescan plug-ins in your VST3 host / DAW.

Using the plug-in
-----------------
  * Text tab: type lyrics (one syllable per note; extra syllables wrap to the
    first note).
  * Synth tab: accent, glide, vibrato, depth, micro, vocal hit, consonant lead
    and the eq / perf / protect consonants switches.
  * Presets: the list in the top bar, with load / save buttons. Renaming and
    deleting user presets happens in the load dialog (ren / del buttons);
    factory presets are protected.
  * During playback editing is locked; tabs, Save and Help stay available.

Where data is stored
--------------------
  User presets:
    Windows: %APPDATA%\EuroFriend\presets
    Linux:   ~/.config/eurofriend/presets
  Disk cache of voice analysis:
    Windows: %LOCALAPPDATA%\EuroFriend\cache\takes
    Linux:   ~/.cache/eurofriend/takes
  The cache location can be overridden with the EUROFRIEND_CACHE_DIR
  environment variable.

Licenses
--------
  Plug-in code — MIT (see LICENSE, © 2026 nyannel).
  Voice assets — Lem the Shapeshifter Singing Corpus (wik_wav): data under
  CC BY 4.0, character and voicebank under the Lem Voicebank Terms of Use.
  Full texts and attribution are in EuroFriendLem.vst3/Contents/Resources/assets/
  (LICENSE, README.md) and in THIRD_PARTY_NOTICES.md.
  CMUdict — BSD-style (Carnegie Mellon University), WORLD — modified BSD
  (M. Morise), VST 3 SDK — MIT (Steinberg Media Technologies GmbH).

Sources and updates: https://github.com/nyannel/EuroFriendLem
