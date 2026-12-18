# libfreeaptx
This filter decodes raw aptX and aptX HD audio (.aptx, .aptxhd), the Bluetooth A2DP codecs, using libfreeaptx, to 24-bit stereo. Raw aptX carries no header: the variant is detected from the data, the sample rate defaults to 48 kHz.

Raw aptX is the bare code-word stream: 4 octets (aptX) or 6 octets (aptX HD)
per 4 stereo samples, with nothing saying which variant it is nor at what
rate it was recorded.

- **Variant.** The decoder checks a parity bit in every code word. From the
  start of a stream the wrong variant fails within a few code words, so the
  filter tries the first kilobyte both ways and keeps the one that decodes.
  When neither does (a stream cut in the middle), the extension decides.
- **Sample rate.** It cannot be read from the file. The filter assumes
  48000 Hz, as ffmpeg does when it reads a raw aptX file; the `sr` option
  changes it, but the player page cannot pass filter options, so in the
  player a file recorded at 44.1 kHz plays about 9 % fast.

## What was measured

On a 10 s stereo excerpt encoded at 48 kHz by ffmpeg's `aptx` and `aptx_hd`
encoders, the output is identical, sample for sample, to ffmpeg's aptX and
aptX HD decoders, 90 samples later: the codec has a latency of 90 samples,
which libfreeaptx removes and ffmpeg does not. Against the source, the SNR is
26.6 dB for aptX and 37.9 dB for aptX HD, the same through libfreeaptx's own
encoder.

## Requirements

[CMake](https://cmake.org/) is used as a build system. To install it, follow
[Debian build instructions](developing_in_debian.md).

[Emscripten SDK](https://emscripten.org/) is required for building
WebAssembly artifacts. To install it, follow the
[Download and Install](https://emscripten.org/docs/getting_started/downloads.html)
guide:

```bash
cd $OPT

# Get the emsdk repo.
git clone https://github.com/emscripten-core/emsdk.git

# Enter that directory.
cd emsdk

# Download and install the latest SDK tools.
./emsdk install latest

# Make the "latest" SDK "active" for the current user. (writes ~/.emscripten file)
./emsdk activate latest
```

## Building the accessor

```bash
# Setup EMSDK and other environment variables. In practice EMSDK is set to be
# $OPT/emsdk.
source $OPT/emsdk/emsdk_env.sh

# Assuming you are in the root level of the cloned repo :
emcmake cmake .
emmake make
```

Once built, you can use and distribute libfreeaptx_1.wasm with your universal tags.

## Documentation

For more details, please visit our documentation at https://bevara.com/documentation/develop/.
