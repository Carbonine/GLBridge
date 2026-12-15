#include "glsl_translate.hpp"

#include <cctype>
#include <cstdlib>
#include <set>
#include <sstream>

namespace glbridge {

namespace {

bool isIdentStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool isIdentChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

std::string trim(std::string const& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// Replaces comments with spaces (keeping newlines) so later passes don't
// have to care about them.
std::string stripComments(std::string const& src) {
    std::string out;
    out.reserve(src.size());
    for (size_t i = 0; i < src.size();) {
        if (src[i] == '/' && i + 1 < src.size() && src[i + 1] == '/') {
            while (i < src.size() && src[i] != '\n') ++i;
        }
        else if (src[i] == '/' && i + 1 < src.size() && src[i + 1] == '*') {
            i += 2;
            while (i < src.size() && !(src[i] == '*' && i + 1 < src.size() && src[i + 1] == '/')) {
                if (src[i] == '\n') out += '\n';
                ++i;
            }
            i += 2;
            out += ' ';
        }
        else {
            out += src[i++];
        }
    }
    return out;
}

struct Token {
    std::string text;
    size_t begin;
    size_t end;
    bool ident;
};

std::vector<Token> tokenize(std::string const& s) {
    std::vector<Token> toks;
    for (size_t i = 0; i < s.size();) {
        char c = s[i];
        if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
        if (isIdentStart(c)) {
            size_t j = i;
            while (j < s.size() && isIdentChar(s[j])) ++j;
            toks.push_back({s.substr(i, j - i), i, j, true});
            i = j;
        }
        else if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1])))) {
            size_t j = i;
            while (j < s.size() && (isIdentChar(s[j]) || s[j] == '.')) ++j;
            toks.push_back({s.substr(i, j - i), i, j, false});
            i = j;
        }
        else {
            toks.push_back({std::string(1, c), i, i + 1, false});
            ++i;
        }
    }
    return toks;
}

bool hasWord(std::string const& s, std::string const& word) {
    for (size_t pos = s.find(word); pos != std::string::npos; pos = s.find(word, pos + 1)) {
        if (pos > 0 && isIdentChar(s[pos - 1])) continue;
        size_t e = pos + word.size();
        if (e < s.size() && isIdentChar(s[e])) continue;
        return true;
    }
    return false;
}

class Translator {
public:
    Translator(ShaderStage stage) : m_stage(stage) {}

    TranslatedShader run(std::string const& input);

private:
    ShaderStage m_stage;
    TranslatedShader m_result;

    std::set<std::string> m_usedCalls;
    bool m_usesUint = false;
    bool m_needTextureLodExt = false;

    struct FragOut {
        std::string name;
        int location;
        bool array;
    };
    std::vector<FragOut> m_fragOuts;

    std::string rewriteWords(std::string const& code);
    std::string processStatement(std::string const& stmt);
    std::string buildHelpers();
};

// Renames GLSL 1.30 built-in calls to our helpers and removes precision
// qualifiers, which GLSL 1.20 treats as reserved words.
std::string Translator::rewriteWords(std::string const& code) {
    static const std::map<std::string, std::string> calls = {
        {"texture", "_glc_texture"},
        {"textureLod", "_glc_textureLod"},
        {"textureProj", "_glc_textureProj"},
        {"textureGrad", "_glc_textureGrad"},
        {"texelFetch", "_glc_texelFetch"},
        {"textureSize", "_glc_textureSize"},
    };
    static const std::set<std::string> dropped = {"highp", "mediump", "lowp", "smooth", "precise"};

    std::string out;
    out.reserve(code.size() + 32);
    for (size_t i = 0; i < code.size();) {
        if (isIdentStart(code[i]) && (i == 0 || !isIdentChar(code[i - 1]))) {
            size_t j = i;
            while (j < code.size() && isIdentChar(code[j])) ++j;
            std::string word = code.substr(i, j - i);
            size_t k = j;
            while (k < code.size() && std::isspace(static_cast<unsigned char>(code[k]))) ++k;
            bool isCall = k < code.size() && code[k] == '(';

            if (auto it = calls.find(word); it != calls.end() && isCall) {
                m_usedCalls.insert(word);
                out += it->second;
            }
            else if (dropped.count(word)) {
                // drop the word
            }
            else {
                if (word == "uint") m_usesUint = true;
                if (isCall && (word == "round" || word == "roundEven" || word == "trunc" ||
                               word == "sinh" || word == "cosh" || word == "tanh")) {
                    m_usedCalls.insert(word);
                }
                out += word;
            }
            i = j;
        }
        else {
            out += code[i++];
        }
    }
    return out;
}

std::string Translator::processStatement(std::string const& stmt) {
    auto toks = tokenize(stmt);
    if (toks.empty()) return stmt;

    static const std::set<std::string> qualifierWords = {
        "in", "out", "uniform", "attribute", "varying", "const", "smooth", "flat",
        "noperspective", "centroid", "invariant", "precise", "highp", "mediump",
        "lowp", "precision", "layout",
    };

    std::map<std::string, std::string> layout;
    std::vector<std::string> quals;
    size_t i = 0;
    for (; i < toks.size(); ++i) {
        auto const& t = toks[i];
        if (!t.ident || !qualifierWords.count(t.text)) break;
        if (t.text == "layout") {
            // layout ( key [= value] , ... )
            if (i + 1 >= toks.size() || toks[i + 1].text != "(") return rewriteWords(stmt);
            size_t j = i + 2;
            std::string key, value;
            bool afterEq = false;
            for (; j < toks.size() && toks[j].text != ")"; ++j) {
                if (toks[j].text == ",") {
                    if (!key.empty()) layout[key] = value;
                    key.clear(); value.clear(); afterEq = false;
                }
                else if (toks[j].text == "=") afterEq = true;
                else if (afterEq) value += toks[j].text;
                else key = toks[j].text;
            }
            if (!key.empty()) layout[key] = value;
            i = j; // points at ')'
            continue;
        }
        quals.push_back(t.text);
    }

    if (!quals.empty() && quals.front() == "precision") return "";
    if (i >= toks.size()) {
        // Something like `layout(std140) uniform;` that 1.20 can't express.
        return layout.empty() ? rewriteWords(stmt) : "";
    }

    auto has = [&](char const* q) {
        for (auto& s : quals) if (s == q) return true;
        return false;
    };

    std::string storage;
    if (has("in")) storage = "in";
    else if (has("out")) storage = "out";
    else if (has("uniform")) storage = "uniform";
    else if (has("attribute")) storage = "attribute";
    else if (has("varying")) storage = "varying";

    if (storage.empty() && layout.empty() && quals.empty()) return rewriteWords(stmt);

    // Split the remaining tokens into declarators.
    struct Decl { std::string name; int arraySize; };
    std::vector<Decl> decls;
    {
        std::vector<std::vector<Token>> chunks(1);
        int depth = 0;
        for (size_t j = i; j < toks.size(); ++j) {
            auto const& t = toks[j];
            if (t.text == "(" || t.text == "[") ++depth;
            if (t.text == ")" || t.text == "]") --depth;
            if (t.text == ";" && depth == 0) break;
            if (t.text == "," && depth == 0) { chunks.emplace_back(); continue; }
            chunks.back().push_back(t);
        }
        for (auto& c : chunks) {
            // Cut an initializer.
            for (size_t k = 0; k < c.size(); ++k) {
                if (c[k].text == "=") { c.resize(k); break; }
            }
            int arraySize = 0;
            if (!c.empty() && c.back().text == "]") {
                size_t open = c.size() - 1;
                while (open > 0 && c[open].text != "[") --open;
                arraySize = 1;
                if (c.size() - open == 3) {
                    arraySize = std::atoi(c[open + 1].text.c_str());
                    if (arraySize <= 0) arraySize = 1;
                }
                c.resize(open);
            }
            if (!c.empty() && c.back().ident) decls.push_back({c.back().text, arraySize});
        }
    }

    auto layoutInt = [&](char const* key) -> int {
        auto it = layout.find(key);
        if (it == layout.end() || it->second.empty()) return -1;
        return std::atoi(it->second.c_str());
    };

    // Rebuild the qualifier list for GLSL 1.20.
    std::vector<std::string> newQuals;
    bool dropStatement = false;
    bool isVertexInput = false;

    if (storage == "in" || storage == "attribute") {
        if (m_stage == ShaderStage::Vertex) {
            isVertexInput = true;
            newQuals.push_back("attribute");
            int loc = layoutInt("location");
            if (loc >= 0) {
                for (auto& d : decls) {
                    m_result.attribLocations[d.name] = loc;
                    loc += d.arraySize > 0 ? d.arraySize : 1;
                }
            }
        }
        else {
            newQuals.push_back("varying");
        }
    }
    else if (storage == "out" || storage == "varying") {
        if (m_stage == ShaderStage::Fragment && storage == "out") {
            int loc = layoutInt("location");
            if (loc < 0) loc = static_cast<int>(m_fragOuts.size());
            for (auto& d : decls) {
                m_fragOuts.push_back({d.name, loc, d.arraySize > 0});
                loc += d.arraySize > 0 ? d.arraySize : 1;
            }
            dropStatement = true;
        }
        else {
            newQuals.push_back("varying");
        }
    }
    else if (storage == "uniform") {
        newQuals.push_back("uniform");
        int loc = layoutInt("location");
        if (loc >= 0) {
            for (auto& d : decls) {
                if (d.arraySize > 0) {
                    for (int k = 0; k < d.arraySize; ++k) {
                        m_result.uniformLocations[loc + k] = d.name + "[" + std::to_string(k) + "]";
                    }
                    loc += d.arraySize;
                }
                else {
                    m_result.uniformLocations[loc++] = d.name;
                }
            }
        }
        int binding = layoutInt("binding");
        if (binding >= 0) {
            for (auto& d : decls) {
                if (d.arraySize > 0) {
                    for (int k = 0; k < d.arraySize; ++k) {
                        m_result.samplerBindings[d.name + "[" + std::to_string(k) + "]"] = binding + k;
                    }
                    binding += d.arraySize;
                }
                else {
                    m_result.samplerBindings[d.name] = binding++;
                }
            }
        }
    }

    if (dropStatement) {
        std::string defs = "\n";
        for (auto& d : decls) defs += "#define " + d.name + " @@GLC_FRAGOUT_" + d.name + "@@\n";
        return defs;
    }

    std::string prefix;
    for (auto& q : quals) {
        if (q == "in" || q == "out" || q == "uniform" || q == "attribute" || q == "varying") continue;
        if (q == "smooth" || q == "precise" || q == "highp" || q == "mediump" || q == "lowp") continue;
        // Interpolation qualifiers are not allowed on vertex attributes.
        if (isVertexInput && (q == "flat" || q == "noperspective" || q == "centroid")) continue;
        prefix += q + " ";
    }
    for (auto& q : newQuals) prefix += q + " ";

    // Keep leading whitespace and everything from the type onward verbatim.
    std::string lead = stmt.substr(0, toks.front().begin);
    std::string rest = stmt.substr(toks[i].begin);
    return lead + rewriteWords(prefix + rest);
}

std::string Translator::buildHelpers() {
    bool frag = m_stage == ShaderStage::Fragment;
    std::string h;
    auto used = [&](char const* n) { return m_usedCalls.count(n) > 0; };

    if (m_usesUint) h += "#define uint unsigned int\n";
    if (used("round")) h += "#define round(x) floor((x) + 0.5)\n";
    if (used("roundEven")) h += "#define roundEven(x) floor((x) + 0.5)\n";
    if (used("trunc")) h += "#define trunc(x) (sign(x) * floor(abs(x)))\n";
    if (used("sinh")) h += "#define sinh(x) ((exp(x) - exp(-(x))) * 0.5)\n";
    if (used("cosh")) h += "#define cosh(x) ((exp(x) + exp(-(x))) * 0.5)\n";
    if (used("tanh")) h += "#define tanh(x) ((exp(2.0 * (x)) - 1.0) / (exp(2.0 * (x)) + 1.0))\n";

    if (used("texture")) {
        h +=
            "vec4 _glc_texture(sampler1D s, float c) { return texture1D(s, c); }\n"
            "vec4 _glc_texture(sampler2D s, vec2 c) { return texture2D(s, c); }\n"
            "vec4 _glc_texture(sampler3D s, vec3 c) { return texture3D(s, c); }\n"
            "vec4 _glc_texture(samplerCube s, vec3 c) { return textureCube(s, c); }\n"
            "float _glc_texture(sampler1DShadow s, vec3 c) { return shadow1D(s, c).r; }\n"
            "float _glc_texture(sampler2DShadow s, vec3 c) { return shadow2D(s, c).r; }\n";
        if (frag) {
            h +=
                "vec4 _glc_texture(sampler1D s, float c, float b) { return texture1D(s, c, b); }\n"
                "vec4 _glc_texture(sampler2D s, vec2 c, float b) { return texture2D(s, c, b); }\n"
                "vec4 _glc_texture(sampler3D s, vec3 c, float b) { return texture3D(s, c, b); }\n"
                "vec4 _glc_texture(samplerCube s, vec3 c, float b) { return textureCube(s, c, b); }\n";
        }
    }
    if (used("textureProj")) {
        h +=
            "vec4 _glc_textureProj(sampler2D s, vec3 c) { return texture2DProj(s, c); }\n"
            "vec4 _glc_textureProj(sampler2D s, vec4 c) { return texture2DProj(s, c); }\n";
        if (frag) {
            h +=
                "vec4 _glc_textureProj(sampler2D s, vec3 c, float b) { return texture2DProj(s, c, b); }\n"
                "vec4 _glc_textureProj(sampler2D s, vec4 c, float b) { return texture2DProj(s, c, b); }\n";
        }
    }
    if (used("textureLod")) {
        if (frag) m_needTextureLodExt = true;
        h +=
            "vec4 _glc_textureLod(sampler1D s, float c, float l) { return texture1DLod(s, c, l); }\n"
            "vec4 _glc_textureLod(sampler2D s, vec2 c, float l) { return texture2DLod(s, c, l); }\n"
            "vec4 _glc_textureLod(sampler3D s, vec3 c, float l) { return texture3DLod(s, c, l); }\n"
            "vec4 _glc_textureLod(samplerCube s, vec3 c, float l) { return textureCubeLod(s, c, l); }\n";
    }
    if (used("textureGrad")) {
        m_needTextureLodExt = true;
        h += "vec4 _glc_textureGrad(sampler2D s, vec2 c, vec2 dx, vec2 dy) { return texture2DGradARB(s, c, dx, dy); }\n";
    }
    if (used("texelFetch")) {
        h +=
            "vec4 _glc_texelFetch(sampler1D s, int c, int l) { return texelFetch1D(s, c, l); }\n"
            "vec4 _glc_texelFetch(sampler2D s, ivec2 c, int l) { return texelFetch2D(s, c, l); }\n"
            "vec4 _glc_texelFetch(sampler3D s, ivec3 c, int l) { return texelFetch3D(s, c, l); }\n";
    }
    if (used("textureSize")) {
        h +=
            "int _glc_textureSize(sampler1D s, int l) { return textureSize1D(s, l); }\n"
            "ivec2 _glc_textureSize(sampler2D s, int l) { return textureSize2D(s, l); }\n"
            "ivec3 _glc_textureSize(sampler3D s, int l) { return textureSize3D(s, l); }\n"
            "ivec2 _glc_textureSize(samplerCube s, int l) { return textureSizeCube(s, l); }\n";
    }
    return h;
}

TranslatedShader Translator::run(std::string const& input) {
    m_result = {};
    std::string src = stripComments(input);

    // Split into lines, joining preprocessor continuation lines.
    std::vector<std::string> lines;
    {
        std::istringstream ss(src);
        std::string line, pending;
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty() && line.back() == '\\') {
                pending += line.substr(0, line.size() - 1) + " ";
                continue;
            }
            lines.push_back(pending + line);
            pending.clear();
        }
        if (!pending.empty()) lines.push_back(pending);
    }

    static const std::set<std::string> droppedExtensions = {
        "GL_ARB_explicit_attrib_location",
        "GL_ARB_explicit_uniform_location",
        "GL_ARB_separate_shader_objects",
        "GL_ARB_shading_language_420pack",
        "GL_ARB_gpu_shader5",
        "GL_ARB_shading_language_packing",
        "GL_EXT_gpu_shader4",
        "GL_ARB_shader_texture_lod",
    };

    std::string hoisted;  // top-level #extension lines
    std::string body;     // everything else
    int ppDepth = 0;

    std::string stmt;       // current global-scope statement
    std::string block;      // current function or struct body
    int braceDepth = 0;

    for (auto const& rawLine : lines) {
        std::string t = trim(rawLine);
        if (!t.empty() && t[0] == '#') {
            auto toks = tokenize(t.substr(1));
            std::string directive = toks.empty() ? "" : toks[0].text;
            if (directive == "version") continue;
            if (directive == "extension") {
                std::string name = toks.size() > 1 ? toks[1].text : "";
                std::string behavior = toks.size() > 3 ? toks[3].text : "enable";
                if (droppedExtensions.count(name)) continue;
                if (behavior == "require") behavior = "enable";
                std::string line = "#extension " + name + " : " + behavior + "\n";
                if (ppDepth == 0 && braceDepth == 0) hoisted += line;
                else (braceDepth ? block : body) += line;
                continue;
            }
            if (directive == "if" || directive == "ifdef" || directive == "ifndef") ++ppDepth;
            if (directive == "endif" && ppDepth > 0) --ppDepth;

            std::string line = (directive == "define" ? rewriteWords(rawLine) : rawLine) + "\n";
            if (braceDepth) block += line;
            else body += line;
            continue;
        }

        std::string code = rawLine + "\n";
        for (char c : code) {
            if (braceDepth == 0) {
                stmt += c;
                if (c == '{') {
                    body += rewriteWords(stmt);
                    stmt.clear();
                    braceDepth = 1;
                }
                else if (c == ';') {
                    body += processStatement(stmt);
                    stmt.clear();
                }
            }
            else {
                block += c;
                if (c == '{') ++braceDepth;
                else if (c == '}') {
                    if (--braceDepth == 0) {
                        body += rewriteWords(block);
                        block.clear();
                    }
                }
            }
        }
    }
    body += rewriteWords(block);
    body += rewriteWords(stmt);

    // Resolve fragment outputs.
    bool usesFragData = hasWord(body, "gl_FragData");
    bool multi = m_fragOuts.size() > 1;
    for (auto const& o : m_fragOuts) {
        std::string target;
        if (o.array) target = "gl_FragData";
        else if (multi || usesFragData || o.location > 0) target = "gl_FragData[" + std::to_string(o.location) + "]";
        else target = "gl_FragColor";
        std::string marker = "@@GLC_FRAGOUT_" + o.name + "@@";
        for (size_t p = body.find(marker); p != std::string::npos; p = body.find(marker, p)) {
            body.replace(p, marker.size(), target);
        }
    }

    std::string helpers = buildHelpers();

    std::string out = "#version 120\n#extension GL_EXT_gpu_shader4 : enable\n";
    if (m_needTextureLodExt) out += "#extension GL_ARB_shader_texture_lod : enable\n";
    out += hoisted;
    out += helpers;
    out += body;

    m_result.translated = true;
    m_result.source = std::move(out);
    return std::move(m_result);
}

} // namespace

int glslVersionOf(std::string const& source) {
    size_t pos = 0;
    while ((pos = source.find("#", pos)) != std::string::npos) {
        size_t p = pos + 1;
        while (p < source.size() && (source[p] == ' ' || source[p] == '\t')) ++p;
        if (source.compare(p, 7, "version") == 0) {
            p += 7;
            return std::atoi(source.c_str() + p);
        }
        ++pos;
    }
    return 0;
}

bool needsTranslation(std::string const& source) {
    int v = glslVersionOf(source);
    if (v >= 130) return true;
    // Older shaders that lean on explicit-location extensions.
    if (source.find("GL_ARB_explicit_attrib_location") != std::string::npos ||
        source.find("GL_ARB_explicit_uniform_location") != std::string::npos) {
        return true;
    }
    return false;
}

TranslatedShader translateToGLSL120(std::string const& source, ShaderStage stage) {
    if (!needsTranslation(source)) {
        TranslatedShader r;
        r.source = source;
        return r;
    }
    return Translator(stage).run(source);
}

} // namespace glbridge
