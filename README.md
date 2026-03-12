# oooo

<p align="center">
  <a href="https://oooo.audio">
  <img src="https://github.com/schollz/oooo-vst/raw/main/engine/oooo.png" width="408px" border="0" alt="croc">
  </a>
</p>


oooo is a plugin by [Infinite Digits](https://infinitedigits.co) that has been in the works for half a decade. It started as a script for [monome norns](https://monome.org/docs/norns/) called [oooooo](https://github.com/schollz/oooooo) (2020), evolved into similar scripts like [acrostic](https://github.com/schollz/acrostic) (2021) and [ouroboros](https://github.com/schollz/ouroboros-norns) (2023) and was used in multiple [SuperCollider performances](https://github.com/schollz/performances/blob/135eac009aa945f7a623bfee39f3f3b2876f9b36/20241027/Ouroboros2.sc#L369) (2024), and eventually a JACK client called [oooooooo](https://github.com/schollz/oooooooo) (2025). This style of tool has been utilized for three Infinite Digits albums: [generations](https://infinitedigits.bandcamp.com/album/generations), [at the place](https://infinitedigits.bandcamp.com/album/at-the-place), and [for the theatre of the flat imagination](https://infinitedigits.bandcamp.com/album/for-the-theatre-of-the-flat-imagination).

The core of this instrument are digital tape loops that can be created, destroyed, recorded and played, be leveled, panned, slowed, sped up, shortened, lengthened, overdubbed, destroyed, warbled, blown out. Every parameter has an LFO. It also includes features I use a lot in my own music practice: the ability to play loops like a mellotron with MIDI or the [monome grid](/docs/#grid), and a stereo version of my favorite reverb from Dattorro's effect design [paper](https://ccrma.stanford.edu/~dattorro/EffectDesignPart1.pdf).

Use the oooo tool as a standalone instrument or within a DAW. But in many ways, oooo is a DAW, so enjoy it as a DAW within a DAW.

## this repo

This repo exists as the source code repository for the oooo engine, live-coding environment, and patched third-party codebases (libmonome, lua). The licenses for this codebase and the respective dependencies are outlined below. 

What is *not* in this repo (currently) is the JUCE application developed from this engine, which is available for download at [oooo.audio](https://oooo.audio/downloads). Once I recoup the costs of licensing fees and development fees I will open-source the entire JUCE project as well.

## the engine

The engine is a stereo audio looper written in C++ built around a central `Engine` class that orchestrates several modules: each loop is represented as a `Voice` that owns a dual-head transport (`CoreTransport`) for click-free boundary crossfading, a recording state machine that handles pre/post-roll fades, SVF filters, and optional tape emulation. A sample-accurate `Scheduler` dispatches commands (record start/stop, loop boundary changes, position cuts) at precise sample offsets using a lock-free SPSC queue. A `RoutingMatrix` handles stereo input-to-voice and voice-to-voice gains with one-block delay to avoid feedback loops, an `FxBus` manages reverb send processing, and a `LoopEditing` module handles non-real-time operations like extending, copying, and WAV export. Per-block audio flows: external input → routing matrix → per-voice processing (transport + recording + filters + tape) → FX bus → mixed output.

## the live coding runtime (`lico`)

The live coding runtime is a browser-based Lua IDE that decouples scripting from the JUCE plugin architecture. It has three components: an editor (`lico-web`), a server embedding Lua (`lico-runtime`), and a JSON-over-WebSocket protocol connecting them — bound to loopback only (`127.0.0.1:17321`). Users write Lua in the browser and execute it against a persistent Lua VM; the runtime captures `print()` output and errors and streams them back as console messages. The `o.*` API exposes loop and engine control (create, delete, record, play, set parameters) from Lua, and autocomplete merges local keyword suggestions with runtime symbol discovery by introspecting the live Lua global state. Similar to the monome norns, a dedicated worker thread polls both incoming WebSocket messages and internal schedulers, allowing metro and clock functions (`clock.run()`, `clock.sync()`, `metro.start()`).

## monome

The monome integration is a C++ wrapper around [libmonome](https://github.com/monome/libmonome) that connects monome grid hardware to the oooo plugin. A `GridRuntime` class handles cross-platform device enumeration and connection (serial on Linux/macOS, COM ports on Windows), button event polling, and LED control. The JUCE-side `JuceMonomeHost` runs a ~60 FPS worker thread that renders  animations from pressed cells. The vendored libmonome copy (`monome/third-party/libmonome/`) differs from upstream only in Windows/MSVC compatibility patches ([patch.diff](monome/third-party/libmonome/patch.diff)).


## links

- website: [https://oooo.audio/](https://oooo.audio/)
- about: [https://oooo.audio/about](https://oooo.audio/about)
- downloads: [https://oooo.audio/downloads](https://oooo.audio/downloads)
- buy: [https://oooo.audio/purchase](https://oooo.audio/purchase)
- docs: [https://oooo.audio/docs](https://oooo.audio/docs)
- changelog: [https://oooo.audio/changelog](https://oooo.audio/changelog)

# Acknowledgements

This tool wouldn't be possible without the inspiration from monome's [softcut](https://github.com/monome/softcut-lib) library created and maintained by Ezra Buchla and Brian Crabtree for the monome norns.

# License
This project is licensed under **GNU General Public License v3.0 (GPL-3.0)**.

Dependency and vendored license summary (one-line notices):

## core and vendored components
| Project | License | Copyright / notice |
|---|---|---|
| JUCE Framework (v8.0.12) | Dual-license model (GPL/commercial); this distribution uses a commercial JUCE license | JUCE project notice: [https://juce.com/](https://juce.com/) |
| libmonome | Permissive ISC-style license | Copyright (c) 2010 William Light; Copyright (c) 2013 Nedko Arnaudov |
| Lua | MIT | Copyright (C) 1994-2025 Lua.org, PUC-Rio |
| monome/norns Lua sources (partial/adaptations) | GPL-3.0 | Some Lua source files in this project are derived from monome/norns (GNU General Public License v3.0) |
| nlohmann/json | MIT | Copyright (c) 2013-2026 Niels Lohmann |
| Asio | Boost Software License 1.0 | Copyright/attribution notice included in upstream Asio distribution |
| WebSocket++ | BSD-3-Clause style | Copyright (c) 2014 Peter Thorson |
| WebSocket++ bundled Base64 (`base64.hpp`) | Permissive zlib-style license | Copyright (C) 2004-2008 Rene Nyffenegger |
| WebSocket++ bundled SHA1 (`sha1.hpp`) | BSD-3-Clause | Copyright (c) 2011 Micael Hildenborg |
| WebSocket++ bundled MD5 (`md5.hpp`) | Permissive zlib-style license | Copyright (C) 1999, 2002 Aladdin Enterprises; L. Peter Deutsch |
| WebSocket++ bundled UTF-8 validation (`utf8_validation.hpp`) | MIT | Copyright (c) 2008-2009 Bjoern Hoehrmann |
| libcurl (linked) | curl license (MIT/X-derivative) | Use copyright/notice from the exact libcurl build you redistribute |