#include "backend/shader_profiles.hpp"
#include <fstream>
#include <cstdio>
using namespace vsc::backend;
int main() {
    IrCompileResult f, v;
    if (!compile_fragment_texture_tint_alpha_discard({"uCut", 1, 0}, {"uTintColor", 2}, {"tex", 0},
                                                     0, 0, f)) {
        fprintf(stderr, "%s\n", f.error.c_str());
        return 1;
    }
    if (!compile_vertex_passthrough_varying({"aPosition", 4, 0}, {"aTexcoord", 2, 4},
                                            IrVaryingSemantic::TexCoord, 0, 0, v)) {
        fprintf(stderr, "%s\n", v.error.c_str());
        return 2;
    }
    std::ofstream fo("../texture_tint_alpha_discard.gxp", std::ios::binary);
    fo.write((const char *)f.gxp.data(), f.gxp.size());
    std::ofstream vo("../clip_position_uv.gxp", std::ios::binary);
    vo.write((const char *)v.gxp.data(), v.gxp.size());
    printf("fragment %zu B vertex %zu B\n", f.gxp.size(), v.gxp.size());
    return 0;
}
