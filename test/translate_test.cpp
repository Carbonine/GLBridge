// Translates every shader given on the command line and writes the result
// next to it with a .120 suffix, so it can be checked with glslangValidator.
#include "../src/glsl_translate.hpp"
#include <fstream>
#include <iostream>
#include <sstream>

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        std::string path = argv[i];
        std::ifstream f(path);
        std::stringstream ss; ss << f.rdbuf();
        auto stage = path.find(".frag") != std::string::npos ? glcompat::ShaderStage::Fragment : glcompat::ShaderStage::Vertex;
        auto r = glcompat::translateToGLSL120(ss.str(), stage);
        std::string ext = stage == glcompat::ShaderStage::Fragment ? ".frag" : ".vert";
        std::ofstream(path + ".120" + ext) << r.source;
        std::cout << path << (r.translated ? " translated" : " unchanged");
        for (auto& [n, l] : r.attribLocations) std::cout << " attrib " << n << "=" << l;
        for (auto& [l, n] : r.uniformLocations) std::cout << " uniform " << n << "=" << l;
        for (auto& [n, b] : r.samplerBindings) std::cout << " binding " << n << "=" << b;
        std::cout << "\n";
    }
}
