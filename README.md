# Remixxx

![Remixxx icon](res/images/icons/64x64/apps/mixxx.png)

Free, open source DJ software for Linux, forked from [Mixxx].

> **Remixxx is a fork of Mixxx, and most of the additions are made with AI.**
> Nearly everything here is the work of the [Mixxx] team and its contributors.
> The features added on top are directed by the Remixxx maintainer and mostly
> written by an AI assistant (Claude). Remixxx is not made or supported by the
> Mixxx team.

The goal: less preparation, no restarts during a set, a modern look, and smooth
running on weak laptops, without losing anything that already works in Mixxx.

**Status: early development.** Remixxx is based on Mixxx 2.6.1. The additions
have only been tested on Ubuntu with a generated song, not yet with real music,
a controller or a live set. For a gig, use [Mixxx][download-stable].

## What Remixxx adds

These work today, on top of everything in Mixxx 2.6.1:

- **Bar lines on the waveform.** The first beat of each bar stands out from the
  other beats. You set bar 1 yourself, and it works for songs in 4/4.
- **More beatgrid buttons.** Set bar 1 at the play position, move the bars by one
  beat, or move the grid by half a beat, left or right. The LateNight and Tango
  skins have all the buttons, Deere has a smaller set, and Shade has none.
- **Controllers reconnect on their own.** Unplug a MIDI controller and plug it back
  in, and it works again without a restart. Songs, loops and effects keep running,
  and knobs you moved in the meantime don't make the sound jump. Linux only, and
  not tested with a real controller yet.

![Waveform with bar lines, next to the beatgrid buttons](.github/images/bar-lines.png)

## Planned

None of these are ready yet:

- Reconnect USB HID controllers without restarting (MIDI works already)
- Set where a mix in or mix out ends, and get a hotcue 32 beats before it
- Analyze songs automatically when they are added to a chosen crate, including bar 1
- Add song requests during a set without restarting
- Colored song sections on the waveform
- Automatic hotcues
- A new look
- An easy Fedora install

## Build it on Fedora

There is no ready-made package yet, and these steps have not been confirmed on
Fedora.

1. Download the code:

   ```sh
   git clone -b remixxx https://github.com/vovakraft7260/remixxx.git
   ```

2. Go into the folder:

   ```sh
   cd remixxx
   ```

3. Install what the build needs. This also adds the RPM Fusion repository:

   ```sh
   tools/rpm_buildenv.sh setup
   ```

4. Prepare the build:

   ```sh
   cmake -S . -B build -G Ninja
   ```

5. Build it:

   ```sh
   cmake --build build
   ```

6. Start it with its own settings folder, so it stays separate from your
   normal Mixxx library:

   ```sh
   ./build/mixxx --settings-path ~/.remixxx
   ```

The program file is still called `mixxx`. For other systems, see the
[Mixxx build guide][build-guide] and use the code from this repository.

## Help

Remixxx works like Mixxx, so the [Mixxx manual][manual] and [Mixxx wiki][wiki]
cover everything except the additions above.

Please don't report Remixxx problems to the Mixxx team. If a problem also happens
in the original Mixxx, report it [to Mixxx][mixxx-issues].

## Credits and license

Remixxx exists because of the [Mixxx] team and everyone who has contributed to
it since 2001. If you find it useful, consider
[donating to Mixxx][donate].

Like Mixxx, Remixxx is free software under the GNU General Public License,
version 2 or later. See [LICENSE](LICENSE) for the full text and the licenses of
the included libraries.

[mixxx]: https://mixxx.org
[download-stable]: https://mixxx.org/download/#stable
[build-guide]: https://github.com/mixxxdj/mixxx/wiki#compile-mixxx-from-source-code
[manual]: https://manual.mixxx.org/
[wiki]: https://github.com/mixxxdj/mixxx/wiki
[mixxx-issues]: https://github.com/mixxxdj/mixxx/issues
[donate]: https://mixxx.org/donate
