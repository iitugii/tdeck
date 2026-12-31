#include "cortana_wake.h"
#include "cortana_model.h"

#include <new>
#include <stdlib.h>
#include <string.h>

#include "tensorflow/lite/core/c/common.h"
#include "tensorflow/lite/micro/micro_allocator.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/micro_resource_variable.h"
#include "tensorflow/lite/schema/schema_generated.h"

extern "C" {
#include "frontend.h"
#include "frontend_util.h"
}

#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
static void *allocate(size_t bytes) { return heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
#else
static void *allocate(size_t bytes) { return aligned_alloc(16, (bytes + 15) & ~size_t(15)); }
#endif

namespace {
constexpr int sampleRate = 16000;
constexpr int featureCount = 40;                 // per 10 ms slice
constexpr size_t arenaBytes = 64 * 1024;         // the model needs under 30 KB on the ESP32-S3
constexpr size_t variableArenaBytes = 2 * 1024;
constexpr int maxVariables = 20;
constexpr int warmupSlices = 100;                // 1 s
constexpr int opCount = 20;

using Ops = tflite::MicroMutableOpResolver<opCount>;

FrontendState frontend;
tflite::MicroInterpreter *interpreter = nullptr;
bool ready = false;
int strideStep = 0;
int warmup = 0;
uint8_t scores[cortanaModelWindow] = {};
int scoreIndex = 0;

// Every operation microWakeWord models use, so a retrained model drops in without code changes.
bool addOps(Ops &ops)
{
    return ops.AddCallOnce() == kTfLiteOk && ops.AddVarHandle() == kTfLiteOk && ops.AddReshape() == kTfLiteOk &&
           ops.AddReadVariable() == kTfLiteOk && ops.AddStridedSlice() == kTfLiteOk &&
           ops.AddConcatenation() == kTfLiteOk && ops.AddAssignVariable() == kTfLiteOk &&
           ops.AddConv2D() == kTfLiteOk && ops.AddMul() == kTfLiteOk && ops.AddAdd() == kTfLiteOk &&
           ops.AddMean() == kTfLiteOk && ops.AddFullyConnected() == kTfLiteOk && ops.AddLogistic() == kTfLiteOk &&
           ops.AddQuantize() == kTfLiteOk && ops.AddDepthwiseConv2D() == kTfLiteOk &&
           ops.AddAveragePool2D() == kTfLiteOk && ops.AddMaxPool2D() == kTfLiteOk && ops.AddPad() == kTfLiteOk &&
           ops.AddPack() == kTfLiteOk && ops.AddSplitV() == kTfLiteOk;
}

bool startFrontend()
{
    FrontendConfig config = {};
    config.window.size_ms = 30;
    config.window.step_size_ms = 10;
    config.filterbank.num_channels = featureCount;
    config.filterbank.lower_band_limit = 125.0;
    config.filterbank.upper_band_limit = 7500.0;
    config.noise_reduction.smoothing_bits = 10;
    config.noise_reduction.even_smoothing = 0.025;
    config.noise_reduction.odd_smoothing = 0.06;
    config.noise_reduction.min_signal_remaining = 0.05;
    config.pcan_gain_control.enable_pcan = 1;
    config.pcan_gain_control.strength = 0.95;
    config.pcan_gain_control.offset = 80.0;
    config.pcan_gain_control.gain_bits = 21;
    config.log_scale.enable_log = 1;
    config.log_scale.scale_shift = 6;
    return FrontendPopulateState(&config, &frontend, sampleRate) != 0;
}

bool startModel()
{
    uint8_t *arena = static_cast<uint8_t *>(allocate(arenaBytes));
    uint8_t *variableArena = static_cast<uint8_t *>(allocate(variableArenaBytes));
    if (arena == nullptr || variableArena == nullptr) return false;

    const tflite::Model *model = tflite::GetModel(cortanaModel);
    if (model->version() != TFLITE_SCHEMA_VERSION) return false;
    static Ops ops;
    if (!addOps(ops)) return false;
    tflite::MicroAllocator *allocator = tflite::MicroAllocator::Create(variableArena, variableArenaBytes);
    tflite::MicroResourceVariables *variables = tflite::MicroResourceVariables::Create(allocator, maxVariables);
    static tflite::MicroInterpreter instance(model, ops, arena, arenaBytes, variables);
    if (instance.AllocateTensors() != kTfLiteOk) return false;

    const TfLiteTensor *input = instance.input(0);
    const TfLiteTensor *output = instance.output(0);
    if (input->type != kTfLiteInt8 || input->dims->size != 3 || input->dims->data[2] != featureCount) return false;
    if (output->type != kTfLiteUInt8) return false;
    interpreter = &instance;
    return true;
}

// The frontend gives roughly 0..670; training divided that by 25.6 and quantized 0..26 to int8.
int8_t quantize(uint16_t value)
{
    int32_t scaled = ((int32_t)value * 256 + 333) / 666 - 128;
    return (int8_t)(scaled > 127 ? 127 : scaled);
}

// One 10 ms slice of features. True when the average of the last scores passes the cutoff.
bool feedSlice(const FrontendOutput &slice)
{
    TfLiteTensor *input = interpreter->input(0);
    int8_t *row = input->data.int8 + strideStep * featureCount;
    for (int i = 0; i < featureCount; i++) row[i] = quantize(slice.values[i]);
    if (warmup > 0) warmup--;
    if (++strideStep < input->dims->data[1]) return false;
    strideStep = 0;
    if (interpreter->Invoke() != kTfLiteOk) return false;
    scores[scoreIndex] = interpreter->output(0)->data.uint8[0];
    scoreIndex = (scoreIndex + 1) % cortanaModelWindow;
    return warmup == 0 && CortanaWakeScore() > cortanaModelCutoff;
}
}

bool CortanaWakeInit()
{
    static bool tried = false;
    if (!tried) {
        tried = true;
        ready = startFrontend() && startModel();
    }
    if (ready) CortanaWakeReset();
    return ready;
}

void CortanaWakeReset()
{
    if (!ready) return;
    FrontendReset(&frontend);
    memset(scores, 0, sizeof(scores));
    strideStep = 0;
    warmup = warmupSlices;
}

bool CortanaWakeFeed(const int16_t *samples, size_t count)
{
    if (!ready) return false;
    while (count > 0) {
        size_t used = 0;
        FrontendOutput slice = FrontendProcessSamples(&frontend, samples, count, &used);
        samples += used;
        count -= used;
        if (slice.size != (size_t)featureCount) continue;
        if (feedSlice(slice)) {
            CortanaWakeReset();
            return true;
        }
    }
    return false;
}

float CortanaWakeScore()
{
    int sum = 0;
    for (uint8_t score : scores) sum += score;
    return sum / (255.0f * cortanaModelWindow);
}
