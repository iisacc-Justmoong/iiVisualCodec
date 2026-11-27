#include <iiVisualCodec/VisionOperations.h>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

using namespace ii::visual;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; std::exit(1); } } while (false)

int main() {
    namespace v = vision;
    v::Object previous; previous.class_id = 1; previous.confidence = 0.9f;
    previous.box = {1, 1, 2, 2}; previous.track_id = 42;
    previous.mask = v::Mask{2, 2, {0, 64, 128, 255}};
    v::InstanceMaskExtractor masks;
    auto extracted = masks.execute(std::span(&previous, 1), 4, 4);
    CHECK(extracted && extracted->size() == 1 && extracted->front().track_id == 42);
    CHECK(extracted->front().mask.values == std::vector<std::uint8_t>({0,0,0,0, 0,0,64,0, 0,128,255,0, 0,0,0,0}));
    auto no_mask = previous; no_mask.mask.reset();
    CHECK(!masks.execute(std::span(&no_mask, 1), 4, 4));
    v::Limits small; small.tensor_bytes = 15;
    CHECK(!masks.execute(std::span(&previous, 1), 4, 4, small));

    auto matched = previous; matched.box.x = 1.2f; matched.track_id.reset();
    auto fresh = matched; fresh.class_id = 2; fresh.box = {0, 0, 1, 1};
    std::vector<v::Object> current{matched, fresh};
    v::TemporalObjectAssociator associator;
    auto associated = associator.execute(std::span(&previous, 1), current, 4, 4, 42, 0.2f);
    CHECK(associated && associated->objects[0].track_id == 42 && associated->objects[1].track_id == 43 && associated->next_id == 44);
    std::vector<v::Object> duplicate{previous, previous};
    CHECK(!associator.execute(duplicate, current, 4, 4, 0, 0.2f));
    small = {}; small.candidates = 1;
    CHECK(!associator.execute(std::span(&previous, 1), current, 4, 4, 0, 0.2f, small));
    small = {}; small.tensor_bytes = 7;
    CHECK(!associator.execute(std::span(&previous, 1), current, 4, 4, 0, 0.2f, small));
    current[0].track_id = 7;
    CHECK(!associator.execute(std::span(&previous, 1), current, 4, 4, 0, 0.2f));

    v::AutoReframePathPlanner planner;
    const std::vector<v::ReframeSample> samples{{0, v::Box{70, 40, 10, 20}}, {1000000000, v::Box{5, 40, 10, 20}}, {2000000000, {}}};
    auto path = planner.execute(samples, 100, 100, {0.5, 10});
    CHECK(path && path->size() == 3);
    CHECK(std::abs(path->at(0).crop.x - 50) < 1e-5 && path->at(0).crop.width == 50);
    CHECK(std::abs(path->at(1).crop.x - 40) < 1e-5 && path->at(2).crop.x == path->at(1).crop.x);
    auto reversed = samples; reversed[1].timestamp_ns = 0;
    CHECK(!planner.execute(reversed, 100, 100, {0.5, 10}));
    CHECK(!planner.execute(samples, 100, 100, {0, 10}));

    // A high-frequency left region and flat right region have distinct local
    // sharpness; selecting one should not label the other as similarly focused.
    image::Image image{16, 8, std::vector<std::uint8_t>(16 * 8 * 4, 255)};
    for (unsigned y=0; y<8; ++y) for (unsigned x=0; x<16; ++x) {
        const std::uint8_t level = x<8 ? ((x+y)%2 ? 255 : 0) : 128;
        for (unsigned c=0; c<3; ++c) image.rgba[(y*16+x)*4+c] = level;
    }
    v::FocusAreaMaskEstimator focus;
    const v::FocusOptions focus_options{1, 0.2, 1.0};
    auto result = focus.execute(image.view(), v::Point{3,3}, focus_options);
    CHECK(result && result->values[3*16+3] == 255 && result->values[3*16+12] == 0);
    result = focus.execute(image.view(), v::Box{2,2,3,3}, focus_options);
    CHECK(result && result->values[3*16+3] == 255 && result->values[3*16+12] == 0);
    v::Mask seed{16, 8, std::vector<std::uint8_t>(16*8)}; seed.values[3*16+3] = 255;
    result = focus.execute(image.view(), seed, focus_options);
    CHECK(result && result->values[3*16+3] == 255 && result->values[3*16+12] == 0);
    seed.values.assign(16*8, 0);
    CHECK(!focus.execute(image.view(), seed, focus_options));
    std::cout << "vision postprocessing contracts passed\n";
}
