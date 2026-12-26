#include "ai.hpp"
#undef self
#undef __attribute__
#include <objbase.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.AI.MachineLearning.h>
namespace ml = winrt::Windows::AI::MachineLearning;

struct AiModel::Core { ml::LearningModel model{nullptr}; ml::LearningModelSession session{nullptr}; std::mutex mu; };

static void apartment() { thread_local bool once = [] { const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED); (void)hr; return true; }(); (void)once; }

AiModel AiModel::open(const std::string& path, bool gpu, bool keep) {
    static std::mutex mu; static std::map<std::string, std::shared_ptr<Core>> loaded;
    apartment(); std::lock_guard l(mu); AiModel m; auto& slot = loaded[path + (gpu ? "|gpu" : "|cpu")];
    if (!slot) try {
        auto c = std::make_shared<Core>();
        c->model = ml::LearningModel::LoadFromFilePath(winrt::hstring(wide(path)));
        c->session = ml::LearningModelSession(c->model, ml::LearningModelDevice(gpu ? ml::LearningModelDeviceKind::DirectXHighPerformance : ml::LearningModelDeviceKind::Cpu));
        slot = c;
    } catch (const winrt::hresult_error& e) { m.error = utf8(e.message().c_str()); fprintf(stderr, "AI model: %s\n", m.error.c_str()); }
    m.core = slot; if (!slot || !keep) loaded.erase(path + (gpu ? "|gpu" : "|cpu"));
    return m;
}
bool AiModel::run(const std::vector<float>& input, const std::vector<int64_t>& shape, std::vector<float>& output) {
    if (!core) return false;
    apartment(); std::lock_guard l(core->mu);
    try {
        ml::LearningModelBinding bind(core->session);
        bind.Bind(core->model.InputFeatures().GetAt(0).Name(), ml::TensorFloat::CreateFromArray(shape, winrt::array_view<const float>(input.data(), uint32_t(input.size()))));
        auto result = core->session.Evaluate(bind, L"");
        auto view = result.Outputs().Lookup(core->model.OutputFeatures().GetAt(0).Name()).as<ml::TensorFloat>().GetAsVectorView();
        output.resize(view.Size()); view.GetMany(0, winrt::array_view<float>(output.data(), uint32_t(output.size())));
        return true;
    } catch (const winrt::hresult_error& e) { error = utf8(e.message().c_str()); fprintf(stderr, "AI model: %s\n", error.c_str()); return false; }
}
