#include <iiVisualCodec/ReliefExtrusion.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>

using namespace ii::visual;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; std::exit(1); } } while (false)

int main() {
    geometry::ReliefOptions options{1.0, 2.0};
    geometry::SelectionMaskExtrusion selection;
    const std::vector<std::uint8_t> alpha{255, 128};
    auto mesh = selection.execute({2, 1, 0, alpha}, options);
    CHECK(mesh && mesh->positions.size() == 44 && mesh->indices.size() == 66);
    CHECK(geometry::validate(*mesh));
    double zmax = 0, low_height = 0;
    for (const auto& p : mesh->positions) {
        zmax = std::max(zmax, p[2]);
        if (std::abs(p[2] - 2.0 * 128 / 255) < 1e-9) low_height = p[2];
    }
    CHECK(zmax == 2.0 && low_height > 1.0);
    image::Image image{2, 1, {1,2,3,255, 4,5,6,128}};
    geometry::CanvasOutlineExtrusion canvas;
    auto from_image = canvas.execute(image.view(), options);
    CHECK(from_image && from_image->positions == mesh->positions && from_image->indices == mesh->indices);
    CHECK(!selection.execute({2,1,1,alpha}, options));
    CHECK(!selection.execute({2,1,0,alpha}, {0, 2}));
    geometry::ReliefLimits tiny; tiny.geometry.vertices = 3;
    CHECK(!selection.execute({2,1,0,alpha}, options, tiny));

    geometry::VectorPath path;
    path.width = path.height = 3;
    path.curve_steps = path.samples_per_axis = 1;
    path.contours = {
        {{0,0}, {{{3,0},{}}, {{3,3},{}}, {{0,3},{}}}},
        {{1,1}, {{{2,1},{}}, {{2,2},{}}, {{1,2},{}}}}
    };
    geometry::VectorPathExtrusion vector;
    auto ring = vector.execute(path, options);
    CHECK(ring && geometry::validate(*ring));
    bool centre_top = false;
    for (std::size_t i=0; i<ring->indices.size(); i+=3) {
        auto a=ring->positions[ring->indices[i]], b=ring->positions[ring->indices[i+1]], c=ring->positions[ring->indices[i+2]];
        if (a[2]==2 && b[2]==2 && c[2]==2 && (a[0]+b[0]+c[0])/3 > 1 && (a[0]+b[0]+c[0])/3 < 2 &&
            (a[1]+b[1]+c[1])/3 < -1 && (a[1]+b[1]+c[1])/3 > -2) centre_top = true;
    }
    CHECK(!centre_top);
    // A cubic with collinear controls traces the same outer boundary as the
    // original straight edge, including the even-odd hole.
    path.curve_steps = 4;
    path.contours[0].segments[0].controls = std::array<geometry::Vec2,2>{{{1,0},{2,0}}};
    auto curved = vector.execute(path, options);
    CHECK(curved && curved->positions == ring->positions && curved->indices == ring->indices);
    path.samples_per_axis = 0;
    CHECK(!vector.execute(path, options));
    std::cout << "alpha relief extrusion contracts passed\n";
}
