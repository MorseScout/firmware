#pragma once

// At 48 kHz: 2 ms per descriptor, 6 ms total DMA storage. The PCM producer
// writes one descriptor per chunk, leaving two descriptors of scheduling slack.
#define BOARD_AUDIO_DMA_FRAMES 96U
#define BOARD_AUDIO_DMA_DESCRIPTORS 3U
