# PD_SPATIAL_DECODER

# Pd Custom Objects Library
This library contains a collection of custom external objects for Pure Data (Pd), focusing on advanced **Audio Spatialization** and **Network Audio**.

## Compilation

Ensure you have Pure Data installed (or valid source headers). This project is configured for macOS (`pd_darwin`).

```bash
make
```

## spatialization Objects

These objects provide various methods for rendering 3D audio. `vbap`, `vbip`, `wfs`, and `ambi` all share a unified interface for positioning sources and speakers.

### 1. `vbap` (Vector Base Amplitude Panning)
-   **Method**: Amplitude Panning using spherical triangulation.
-   **Usage**: `[vbap <num_inputs> <num_speakers>]`
-   **Output**: Unified multichannel signal.
-   **Characteristics**: Standard panning, energy efficient, good localization for single listener.

### 2. `vbip` (Vector Base Intensity Panning)
-   **Method**: Intensity Panning (Square root of weights).
-   **Usage**: `[vbip <num_inputs> <num_speakers>]`
-   **Output**: Unified multichannel signal.
-   **Characteristics**: Better high-frequency localization than VBAP.

### 3. `wfs` (Wave Field Synthesis)
-   **Method**: Delay-line rendering with distance attenuation ($1/r$).
-   **Usage**: `[wfs <num_inputs> <num_speakers>]`
-   **Output**: Unified multichannel signal.
-   **Characteristics**: Virtual acoustic environments, accurate wavefront curvature, doppler effects, valid for multiple listeners.

### 4. `ambi` (High Order Ambisonics Decoder)
-   **Method**: Sampling Decoder (Legendre Polynomial Summation).
-   **Orders**: Supports 1st through 7th order.
-   **Usage**: `[ambi <num_inputs> <num_speakers>]`
-   **Output**: Unified multichannel signal.
-   **Control**: Change order dynamically with `order <N>` message.
-   **Characteristics**: Holistic soundfield reproduction.

### 5. `binaural` (Binaural Panner)
-   **Method**: Woodworth Model approximation (ITD + ILD + Shadow Filter).
-   **Usage**: `[binaural <num_inputs>]`
-   **Output**: Stereo signal (Left/Right).
-   **Input Control**: List message `N X Y` (Source Index, X, Y) where Y is front (0,1).

---

## Network Audio Objects

Simple TCP-based raw audio streaming objects for local or LAN transmission.

### `netss~` (Network Stream Send)
-   **Usage**: `[netss~ <ip> <port>]`
-   **Function**: Sends raw float audio samples over TCP.

### `netrr~` (Network Stream Receive)
-   **Usage**: `[netrr~ <ip> <port>]`
-   **Function**: Receives raw float audio samples over TCP and buffers them in a ring buffer to prevent dropouts.

---

## Utility Objects

### `midikeyboard`
-   **Usage**: `[midikeyboard]`
-   **Function**: graphical keyboard interface or logic (inspect source for details).

### `mycounter`
-   **Usage**: `[mycounter]`
-   **Function**: A simple integer counter.

---

## Common Interface (Spatialization)

The spatialization objects (`vbap`, `vbip`, `wfs`, `ambi`) use a common OSC-style message format:

**Source Positioning:**
```pd
/obj/N <x> <y> <z>
```
*Moves Source N to position (x, y, z).*

**Speaker Positioning:**
```pd
/speaker/M <x> <y> <z>
```
*Moves Speaker M to position (x, y, z).*

**Ambisonics Order:**
```pd
order <N>
```
*(Only for `ambi` object) Sets decoding order to N (1-7).*
