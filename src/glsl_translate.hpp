#pragma once

// Translates GLSL 1.30+ shaders down to GLSL 1.20 so they compile on an
// OpenGL 2.1 context (for example CrossOver/Wine on macOS).
//
// This file has no OpenGL or Windows dependencies so it can be unit tested
// on any platform.

#include <map>
#include <string>
#include <vector>

namespace glcompat {

enum class ShaderStage { Vertex, Fragment, Other };

struct TranslatedShader {
    // True when the source was rewritten. When false, `source` is a copy of
    // the input and nothing else is filled in.
    bool translated = false;
    std::string source;

    // `layout(location = N) in T name;` in a vertex shader. Applied with
    // glBindAttribLocation before linking.
    std::map<std::string, int> attribLocations;

    // `layout(location = N) uniform T name;`. The key is the uniform name as
    // it should be passed to glGetUniformLocation after linking (array
    // elements are expanded to "name[i]").
    std::map<int, std::string> uniformLocations;

    // `layout(binding = N) uniform sampler* name;`. Applied with glUniform1i
    // after linking.
    std::map<std::string, int> samplerBindings;

    std::vector<std::string> notes;
};

// Returns the GLSL version declared by `#version`, or 0 if there is none.
int glslVersionOf(std::string const& source);

// Decides whether `source` needs translating for a GLSL 1.20 compiler.
bool needsTranslation(std::string const& source);

TranslatedShader translateToGLSL120(std::string const& source, ShaderStage stage);

} // namespace glcompat
