// Runs ONNX models with Windows' own machine learning runtime (Windows.AI.MachineLearning).
#pragma once
#include "foundation.hpp"
struct AiModel {
    struct Core; std::shared_ptr<Core> core; std::string error;
    // Loads once per file and device; later calls return the same model.
    static AiModel open(const std::string& path, bool gpu, bool keep = true);   // keep = false: unloaded with the last reference
    // One float input and one float output (the first ones the model declares).
    bool run(const std::vector<float>& input, const std::vector<int64_t>& shape, std::vector<float>& output);
};
