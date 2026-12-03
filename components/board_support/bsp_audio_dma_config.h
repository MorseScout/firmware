#pragma once

// Force-included only for the retained compatibility BSP. Its audio factory has
// no channel-config parameter, so specialize the default before its call site
// without modifying downloaded managed_components or unrelated I2S users.
#include "driver/i2s_std.h"
#include "include/board_audio_timing.h"

static inline i2s_chan_config_t board_audio_channel_config(int id,
                                                         i2s_role_t role)
{
    i2s_chan_config_t config = I2S_CHANNEL_DEFAULT_CONFIG(id, role);
    config.dma_desc_num = BOARD_AUDIO_DMA_DESCRIPTORS;
    config.dma_frame_num = BOARD_AUDIO_DMA_FRAMES;
    return config;
}

#undef I2S_CHANNEL_DEFAULT_CONFIG
#define I2S_CHANNEL_DEFAULT_CONFIG(id, role) board_audio_channel_config(id, role)
