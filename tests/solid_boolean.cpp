#include <iiVisualCodec/MeshPrimitives.h>
#include <iiVisualCodec/SolidBoolean.h>

#include <cmath>
#include <future>
#include <iostream>
#include <stdexcept>

using namespace ii::visual::geometry;
namespace {
void check(bool value,const char* message) {if (!value) throw std::runtime_error(message);}
double volume(const Mesh& mesh)
{
    double result=0;
    for (std::size_t i=0;i<mesh.indices.size();i+=3) {
        const auto& a=mesh.positions[mesh.indices[i]];const auto& b=mesh.positions[mesh.indices[i+1]];
        const auto& c=mesh.positions[mesh.indices[i+2]];
        result+=a[0]*(b[1]*c[2]-b[2]*c[1])+a[1]*(b[2]*c[0]-b[0]*c[2])+a[2]*(b[0]*c[1]-b[1]*c[0]);
    }
    return std::abs(result)/6.;
}
}
int main() try {
    auto box=textured_box({1,1,1},true);check(bool(box),"cannot create box fixture");
    Scene scene;scene.meshes={*box,*box};scene.nodes.resize(2);
    scene.nodes[0].meshes={0};scene.nodes[1].meshes={1};scene.nodes[1].transform.matrix[3]=1;
    SolidBooleanLimits limits;limits.maximum_face_pairs=1000000;limits.maximum_working_bytes=128U*1024U*1024U;
    const auto first=SolidSceneUnion{}.execute(scene,limits);
    check(first && first->meshes.size()==1 && validate(*first) && std::abs(volume(first->meshes.front())-12.)<1e-6,
          "overlapping boxes must produce the expected closed union");
    auto task=std::async(std::launch::async,[&] {return SolidSceneUnion{}.execute(scene,limits);});
    const auto second=SolidSceneUnion{}.execute(scene,limits);const auto parallel=task.get();
    check(second && parallel && second->meshes.front().indices==parallel->meshes.front().indices &&
          second->meshes.front().positions==parallel->meshes.front().positions,
          "independent solid unions must not interfere across threads");
    auto limited=limits;limited.maximum_face_pairs=1;
    check(!SolidSceneUnion{}.execute(scene,limited),"solid union ignored its face work budget");
    std::cout << "SOLID_BOOLEAN_OK\n";return 0;
} catch (const std::exception& error) {std::cerr << error.what() << '\n';return 1;}
