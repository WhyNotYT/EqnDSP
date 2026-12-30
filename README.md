# EqnDSP

Type a difference equation, like `y[n] = x[n] - 0.5x[n-2]`, and hear what it does to your audio.

EqnDSP is an audio effect for learning how digital filters and effects work. You write the equation, and it runs on every sample that passes through, while you see its frequency response, poles and zeros. Every valid keystroke is heard immediately.

![Typing an equation](screenshots/typing.gif)

## Install

It's a VST3 plugin for 64-bit Linux and Windows. Download the zip for your system from [Releases](https://github.com/WhyNotYT/EqnDSP/releases), and copy the `EqnDSP.vst3` folder inside it to

|                                           |                                      |
| ----------------------------------------- | ------------------------------------ |
| Linux (Ubuntu 22.04 or newer, or similar) | `~/.vst3`                            |
| Windows                                   | `C:\Program Files\Common Files\VST3` |

Then rescan plugins in your DAW, and add EqnDSP as an effect to a track with some audio.

## Behind the scenes

- Equations are compiled with [ExprTk](https://www.partow.net/programming/exprtk/) and calculated once per sample and channel. While you type, the old equation fades into the new one over 20 ms.
- The frequency response is measured: a silent copy of the equation plays a single click, and its output is turned into a spectrum. It listens for about 0.2 seconds, so slower echoes look flat.
- Poles and zeros are calculated: test values find the coefficient and delay of each term, which give the transfer function, and its roots are the poles and zeros. Only linear equations that don't change over time have them. With more than 128 samples of delay there are too many to draw.
- The output is untouched up to 0 dB, and saturates towards +6 dB.

## Build

Needs Linux with [podman](https://podman.io). Both versions are built in containers.

    ./build.sh          # Linux, in dist/linux
    ./build.sh windows  # Windows, in dist/windows
    ./build.sh test     # Linux, and runs the DSP tests
    ./build.sh release  # both, with a zip of each in dist

The interface and plugin format come from [iPlug2](https://github.com/iPlug2/iPlug2).
