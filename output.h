#ifndef YMTUI_OUTPUT_H
#define YMTUI_OUTPUT_H
// Only the device, format conversion and PCM ring buffer are needed.
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MA_NO_GENERATION
#define MA_NO_NULL
#include "vendor/miniaudio.h"
#endif
