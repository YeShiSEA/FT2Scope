/* OpenGL GPU backend for FT2Scope.
 * - Creates its own OpenGL context on a hidden SDL window, renders into an FBO
 *   (so hidden-window default-framebuffer quirks never apply).
 * - Waveforms are drawn directly as GPU line geometry (VBO), while the static
 *   layer is a cached texture quad.
 * - Optional GLSL 4.3 compute shader computes per-channel waveform statistics.
 * - Reads back the composed frame into 0xAARRGGBB pixels for the native canvas.
 */
#include "gpu.h"
#include "gl_min.h"

#include <algorithm>
#include <cstring>
#include <cstdio>

#if __has_include(<SDL2/SDL.h>)
#include <SDL2/SDL.h>
#else
#include "SDL.h"
#endif

#include "applog.h"

namespace FT2Gpu {
namespace {

static const char *kComputeSrc = R"GLSL(
#version 430
layout(local_size_x = 1) in;
layout(std430, binding = 0) buffer InBuf { float data[]; } inBuf;
layout(std430, binding = 1) buffer OutBuf { vec4 res[]; } outBuf;
uniform int uN;
uniform int uStride;
void main() {
    int ch = int(gl_WorkGroupID.y);
    int bx = int(gl_WorkGroupID.x);
    int start = bx * 32;
    int choff = ch * uStride;
    int nblocks = int(gl_NumWorkGroups.x);
    float mn = 1.0e30, mx = -1.0e30, sum = 0.0, ms = 0.0, prev = 0.0;
    for (int i = 0; i < 32; i++) {
        int idx = start + i;
        if (idx >= uN) break;
        float v = inBuf.data[choff + idx];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
        sum += v;
        if (idx > 0) { float d = v - prev; if (d > ms) ms = d; }
        prev = v;
    }
    outBuf.res[ch * nblocks + bx] = vec4(mn, mx, sum, ms);
}
)GLSL";

struct GlApi {
    PFN_glViewport Viewport{};
    PFN_glClearColor ClearColor{};
    PFN_glClear Clear{};
    PFN_glMatrixMode MatrixMode{};
    PFN_glLoadIdentity LoadIdentity{};
    PFN_glOrtho Ortho{};
    PFN_glEnable Enable{};
    PFN_glDisable Disable{};
    PFN_glGenTextures GenTextures{};
    PFN_glDeleteTextures DeleteTextures{};
    PFN_glBindTexture BindTexture{};
    PFN_glTexImage2D TexImage2D{};
    PFN_glTexSubImage2D TexSubImage2D{};
    PFN_glTexParameteri TexParameteri{};
    PFN_glGenFramebuffers GenFramebuffers{};
    PFN_glDeleteFramebuffers DeleteFramebuffers{};
    PFN_glBindFramebuffer BindFramebuffer{};
    PFN_glFramebufferTexture2D FramebufferTexture2D{};
    PFN_glCheckFramebufferStatus CheckFramebufferStatus{};
    PFN_glGenBuffers GenBuffers{};
    PFN_glDeleteBuffers DeleteBuffers{};
    PFN_glBindBuffer BindBuffer{};
    PFN_glBufferData BufferData{};
    PFN_glBufferSubData BufferSubData{};
    PFN_glMapBuffer MapBuffer{};
    PFN_glUnmapBuffer UnmapBuffer{};
    PFN_glGetBufferSubData GetBufferSubData{};
    PFN_glEnableClientState EnableClientState{};
    PFN_glDisableClientState DisableClientState{};
    PFN_glVertexPointer VertexPointer{};
    PFN_glTexCoordPointer TexCoordPointer{};
    PFN_glDrawArrays DrawArrays{};
    PFN_glLineWidth LineWidth{};
    PFN_glPixelStorei PixelStorei{};
    PFN_glReadPixels ReadPixels{};
    PFN_glGetString GetString{};
    PFN_glCreateShader CreateShader{};
    PFN_glShaderSource ShaderSource{};
    PFN_glCompileShader CompileShader{};
    PFN_glGetShaderiv GetShaderiv{};
    PFN_glGetShaderInfoLog GetShaderInfoLog{};
    PFN_glCreateProgram CreateProgram{};
    PFN_glAttachShader AttachShader{};
    PFN_glLinkProgram LinkProgram{};
    PFN_glGetProgramiv GetProgramiv{};
    PFN_glUseProgram UseProgram{};
    PFN_glDeleteShader DeleteShader{};
    PFN_glDeleteProgram DeleteProgram{};
    PFN_glGetUniformLocation GetUniformLocation{};
    PFN_glUniform1i Uniform1i{};
    PFN_glDispatchCompute DispatchCompute{};
    PFN_glBindBufferBase BindBufferBase{};
    PFN_glMemoryBarrier MemoryBarrier{};

    template <typename T> void load(T &dst, const char *name) {
        dst = reinterpret_cast<T>(SDL_GL_GetProcAddress(name));
    }
    void loadAll() {
#define L(field) load(field, "gl" #field)
        L(Viewport); L(ClearColor); L(Clear); L(MatrixMode); L(LoadIdentity);
        L(Ortho); L(Enable); L(Disable); L(GenTextures); L(DeleteTextures);
        L(BindTexture); L(TexImage2D); L(TexSubImage2D); L(TexParameteri);
        L(GenFramebuffers); L(DeleteFramebuffers); L(BindFramebuffer);
        L(FramebufferTexture2D); L(CheckFramebufferStatus);
        L(GenBuffers); L(DeleteBuffers); L(BindBuffer); L(BufferData);
        L(BufferSubData); L(MapBuffer); L(UnmapBuffer); L(GetBufferSubData);
        L(EnableClientState); L(DisableClientState); L(VertexPointer);
        L(TexCoordPointer); L(DrawArrays); L(LineWidth); L(PixelStorei);
        L(ReadPixels); L(GetString);
        L(CreateShader); L(ShaderSource); L(CompileShader); L(GetShaderiv);
        L(GetShaderInfoLog); L(CreateProgram); L(AttachShader); L(LinkProgram);
        L(GetProgramiv); L(UseProgram); L(DeleteShader); L(DeleteProgram);
        L(GetUniformLocation); L(Uniform1i); L(DispatchCompute);
        L(BindBufferBase); L(MemoryBarrier);
#undef L
    }
};

class GlRenderer final : public Renderer {
public:
    explicit GlRenderer(const GpuDeviceInfo &dev) : dev_(dev) {}
    ~GlRenderer() override { destroyAll(); }

    bool valid() const override { return ready_; }
    std::string backendInfo() const override { return backendInfo_; }

    bool resize(int w, int h) override
    {
        if (w < 1 || h < 1) return false;
        if (w == allocW_ && h == allocH_ && pbo_[0] && pbo_[1] && colorTex_) return true;
        allocW_ = w; allocH_ = h;
        w_ = w; h_ = h;
        SDL_GL_MakeCurrent(win_, ctx_);
        // (Re)allocate PBOs for async readback
        for (int i = 0; i < 2; i++) {
            if (!pbo_[i]) gl.GenBuffers(1, &pbo_[i]);
            gl.BindBuffer(GL_PIXEL_PACK_BUFFER, pbo_[i]);
            gl.BufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)w_ * h_ * 4, nullptr, GL_STREAM_DRAW);
        }
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        pboPrimed_ = false;
        pboCur_ = 0;
        if (colorTex_) {
            gl.BindTexture(GL_TEXTURE_2D, colorTex_);
            gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w_, h_, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            gl.BindFramebuffer(GL_FRAMEBUFFER, fbo_);
            gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colorTex_, 0);
            const bool ok = (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
            gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
            if (!ok) return false;
        }
        return true;
    }

    bool uploadBackground(const uint32_t *pixels, int w, int h) override
    {
        if (!ready_ || !pixels || w < 1 || h < 1) return false;
        SDL_GL_MakeCurrent(win_, ctx_);
        gl.BindTexture(GL_TEXTURE_2D, bgTex_);
        if (w != bgW_ || h != bgH_) {
            bgW_ = w; bgH_ = h;
            gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
            gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, bgW_, bgH_, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        } else {
            gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
            gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, bgW_, bgH_, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        }
        return true;
    }

    bool renderFrame(const GpuVertex *lineVerts, int lineVertCount,
                     std::vector<uint32_t> &outPixels) override
    {
        if (!ready_ || w_ < 1 || h_ < 1) return false;
        SDL_GL_MakeCurrent(win_, ctx_);
        gl.BindFramebuffer(GL_FRAMEBUFFER, fbo_);
        gl.Viewport(0, 0, w_, h_);
        gl.ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        gl.MatrixMode(GL_PROJECTION); gl.LoadIdentity();
        gl.Ortho(0.0, (double)w_, (double)h_, 0.0, -1.0, 1.0);
        gl.MatrixMode(GL_MODELVIEW); gl.LoadIdentity();
        gl.Disable(0x0B71); /* GL_DEPTH_TEST */
        gl.Disable(0x0BE2); /* GL_BLEND */
        // Draw background quad (6 vertices)
        if (bgTex_) {
            GpuVertex quad[6];
            auto mk = [](float x, float y, float u, float v) {
                GpuVertex q{ x, y, u, v, 1.0f, 1.0f, 1.0f, 1.0f }; return q;
            };
            quad[0] = mk(0, 0, 0, 0); quad[1] = mk((float)w_, 0, 1, 0);
            quad[2] = mk(0, (float)h_, 0, 1); quad[3] = quad[1];
            quad[4] = quad[2]; quad[5] = mk((float)w_, (float)h_, 1, 1);

            ensureVboCapacity(256 + (size_t)std::max(0, lineVertCount) * sizeof(GpuVertex));
            gl.BindBuffer(GL_ARRAY_BUFFER, vbo_);
            gl.BufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)sizeof(quad), quad);
            setupArrays();
            gl.Enable(GL_TEXTURE_2D);
            gl.BindTexture(GL_TEXTURE_2D, bgTex_);
            gl.DrawArrays(GL_TRIANGLES, 0, 6);
        }
        // Draw all waveforms in a single GPU draw call
        if (lineVerts && lineVertCount > 1) {
            ensureVboCapacity(256 + (size_t)lineVertCount * sizeof(GpuVertex));
            gl.Disable(GL_TEXTURE_2D);
            gl.Disable(GL_BLEND_SAFE());
            gl.LineWidth(1.0f);
            gl.BindBuffer(GL_ARRAY_BUFFER, vbo_);
            // Upload segments after the first 6 vertices' offset (256-aligned)
            gl.BufferSubData(GL_ARRAY_BUFFER, 256, (GLsizeiptr)(lineVertCount * sizeof(GpuVertex)), lineVerts);
            setupArraysAtOffset(256);
            gl.DrawArrays(GL_LINES, 0, lineVertCount);
        }
        teardownArrays();
        gl.BindBuffer(GL_ARRAY_BUFFER, 0);

        // Read back from FBO (rows bottom-up -> flip to top-down)
        outPixels.resize((size_t)w_ * (size_t)h_);
        readbackRaw_.resize((size_t)w_ * (size_t)h_ * 4);
        gl.PixelStorei(GL_PACK_ALIGNMENT, 4);
        const size_t rowBytes = (size_t)w_ * 4;

        /* Async PBO pipeline: enqueue this frame's readback, read the PBO from
           the previous frame (already complete -> no CPU/GPU stall). */
        const int cur = pboCur_;
        if (!pboPrimed_) {
            gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
            gl.ReadPixels(0, 0, w_, h_, GL_RGBA, GL_UNSIGNED_BYTE, readbackRaw_.data());
            for (int r = 0; r < h_; r++)
                std::memcpy(outPixels.data() + (size_t)r * (size_t)w_,
                            readbackRaw_.data() + (size_t)(h_ - 1 - r) * rowBytes, rowBytes);
        } else if (pbo_[1 - cur]) {
            gl.BindBuffer(GL_PIXEL_PACK_BUFFER, pbo_[1 - cur]);
            void *mapped = gl.MapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);
            if (mapped) {
                for (int r = 0; r < h_; r++)
                    std::memcpy(outPixels.data() + (size_t)r * (size_t)w_,
                                (const uint8_t *)mapped + (size_t)(h_ - 1 - r) * rowBytes, rowBytes);
                gl.UnmapBuffer(GL_PIXEL_PACK_BUFFER);
            }
        }
        /* Issue async readPixels into current PBO (offset 0 = PBO storage). */
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, pbo_[cur]);
        gl.ReadPixels(0, 0, w_, h_, GL_RGBA, GL_UNSIGNED_BYTE, (void *)0);
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        pboCur_ = 1 - cur;
        pboPrimed_ = true;

        /* On very first frame outPixels would still be zero; fill via sync read. */
        if (!pboPrimed_ || (outPixels.empty())) { /* already primed */ }
        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        return true;
    }

    bool computeWaveStats(const float *data, int numCh, int n, int stride,
                          std::vector<WaveStats> &out) override
    {
        if (!computeReady_ || !data || numCh <= 0 || n <= 0 || stride < n) return false;
        SDL_GL_MakeCurrent(win_, ctx_);
        const int blocks = (n + 31) / 32;
        const size_t inBytes = (size_t)numCh * (size_t)stride * sizeof(float);
        const size_t outBytes = (size_t)numCh * (size_t)blocks * 16;

        // Ensure SSBO capacity
        if (ssboInCap_ < inBytes) {
            ssboInCap_ = std::max(inBytes, ssboInCap_ * 2);
            gl.BindBuffer(GL_SHADER_STORAGE_BUFFER, ssboIn_);
            gl.BufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)ssboInCap_, nullptr, GL_STREAM_DRAW);
        }
        if (ssboOutCap_ < outBytes) {
            ssboOutCap_ = std::max(outBytes, ssboOutCap_ * 2);
            gl.BindBuffer(GL_SHADER_STORAGE_BUFFER, ssboOut_);
            gl.BufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)ssboOutCap_, nullptr, GL_STREAM_DRAW);
        }
        gl.BindBuffer(GL_SHADER_STORAGE_BUFFER, ssboIn_);
        gl.BufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)inBytes, data);
        gl.BindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, ssboIn_);
        gl.BindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, ssboOut_);

        gl.UseProgram(compProg_);
        gl.Uniform1i(compLocN_, n);
        gl.Uniform1i(compLocStride_, stride);
        gl.DispatchCompute((GLuint)blocks, (GLuint)numCh, 1);
        gl.MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

        std::vector<float> rawOut((size_t)numCh * (size_t)blocks * 4);
        gl.BindBuffer(GL_SHADER_STORAGE_BUFFER, ssboOut_);
        gl.GetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)outBytes, rawOut.data());
        gl.UseProgram(0);

        out.assign((size_t)numCh, WaveStats{ 1.0e30f, -1.0e30f, 0.0f, 0.0f });
        for (int ch = 0; ch < numCh; ch++) {
            WaveStats s{ 1.0e30f, -1.0e30f, 0.0f, 0.0f };
            for (int b = 0; b < blocks; b++) {
                const float *q = &rawOut[((size_t)ch * blocks + b) * 4];
                if (q[0] < s.mn) s.mn = q[0];
                if (q[1] > s.mx) s.mx = q[1];
                s.sum += q[2];
                if (q[3] > s.maxSlope) s.maxSlope = q[3];
            }
            out[ch] = s;
        }
        return true;
    }

private:
    // GL_DEPTH_TEST / GL_BLEND constants without extra header deps
    static unsigned int GL_DEPTH_TEST_SAFE() { return 0x0B71; }
    static unsigned int GL_BLEND_SAFE() { return 0x0BE2; }

    void setupArrays() { setupArraysAtOffset(0); }
    void setupArraysAtOffset(GLintptr base) {
        // VBO is bound to GL_ARRAY_BUFFER when VAO-less pointers are captured.
        gl.EnableClientState(GL_VERTEX_ARRAY);
        gl.EnableClientState(GL_TEXTURE_COORD_ARRAY);
        gl.EnableClientState(GL_COLOR_ARRAY);
        gl.VertexPointer(2, GL_FLOAT_C(), 32, (const void *)base);
        gl.TexCoordPointer(2, GL_FLOAT_C(), 32, (const void *)(base + 8));
        // Color pointer also via vertex attrib style (uses glColorPointer via dlsym-free typedef):
        bindColorPointer(base + 16);
    }
    static unsigned int GL_FLOAT_C() { return 0x1406; }

    void ensureVboCapacity(size_t bytes) {
        if (vboCap_ >= bytes) return;
        size_t newCap = std::max(bytes * 2, vboCap_ * 2);
        gl.BindBuffer(GL_ARRAY_BUFFER, vbo_);
        gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)newCap, 0, GL_STREAM_DRAW);
        vboCap_ = newCap;
    }

    void bindColorPointer(GLintptr offset);
    void teardownArrays() {
        gl.DisableClientState(GL_VERTEX_ARRAY);
        gl.DisableClientState(GL_TEXTURE_COORD_ARRAY);
        gl.DisableClientState(GL_COLOR_ARRAY);
    }

    bool initContext() {
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
        win_ = SDL_CreateWindow("FT2ScopeGPUGL", 0, 0, 256, 256,
                                SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (!win_) {
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
            win_ = SDL_CreateWindow("FT2ScopeGPUGL", 0, 0, 256, 256,
                                    SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        }
        if (!win_) return false;
        ctx_ = SDL_GL_CreateContext(win_);
        if (!ctx_) {
            // Retry without forcing a version/profile (use driver default).
            SDL_GL_ResetAttributes();
            ctx_ = SDL_GL_CreateContext(win_);
        }
        if (!ctx_) return false;
        SDL_GL_MakeCurrent(win_, ctx_);
        gl.loadAll();

        if (gl.GenFramebuffers) {
            gl.GenTextures(1, &colorTex_);
            gl.GenFramebuffers(1, &fbo_);
            gl.BindTexture(GL_TEXTURE_2D, colorTex_);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        gl.GenTextures(1, &bgTex_);
        gl.BindTexture(GL_TEXTURE_2D, bgTex_);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl.GenBuffers(1, &vbo_);
        gl.BindBuffer(GL_ARRAY_BUFFER, vbo_);
        gl.BufferData(GL_ARRAY_BUFFER, 2 * 1024 * 1024, 0, GL_STREAM_DRAW);
        vboCap_ = 2 * 1024 * 1024;
        gl.BindBuffer(GL_ARRAY_BUFFER, 0);

        const char *vstr = (const char *)(gl.GetString ? gl.GetString(GL_VERSION) : nullptr);
        const char *rstr = (const char *)(gl.GetString ? gl.GetString(GL_RENDERER) : nullptr);
        versionStr_ = vstr ? vstr : "unknown";
        rendererStr_ = rstr ? rstr : "unknown";
        backendInfo_ = std::string("OpenGL ") + versionStr_ + " | " + rendererStr_;

        initCompute();
        ready_ = true;
        if (fbo_ && colorTex_)
            ready_ = resize(256, 256);
        return ready_;
    }

    void initCompute() {
        const char *vstr = versionStr_.c_str();
        int maj = 0, minv = 0;
        sscanf(vstr, "%d.%d", &maj, &minv);
        if (maj < 4 || (maj == 4 && minv < 3)) {
            // Check for GL_ARB_compute_shader extension string
            PFN_glGetStringi getStrI = reinterpret_cast<PFN_glGetStringi>(SDL_GL_GetProcAddress("glGetStringi"));
            (void)getStrI;
            return;
        }
        if (!gl.CreateShader || !gl.DispatchCompute || !gl.BindBufferBase) return;
        GLuint sh = gl.CreateShader(GL_COMPUTE_SHADER);
        if (!sh) return;
        const GLchar *src = kComputeSrc;
        gl.ShaderSource(sh, 1, &src, nullptr);
        gl.CompileShader(sh);
        GLint ok = 0;
        gl.GetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[512] = {};
            gl.GetShaderInfoLog(sh, sizeof(log), nullptr, log);
            AppLog::add("ui", "WARN", "OpenGL compute shader compile failed: %s", log);
            gl.DeleteShader(sh);
            return;
        }
        compProg_ = gl.CreateProgram();
        gl.AttachShader(compProg_, sh);
        gl.LinkProgram(compProg_);
        gl.GetProgramiv(compProg_, GL_LINK_STATUS, &ok);
        gl.DeleteShader(sh);
        if (!ok) {
            AppLog::add("ui", "WARN", "OpenGL compute program link failed");
            gl.DeleteProgram(compProg_); compProg_ = 0;
            return;
        }
        compLocN_ = gl.GetUniformLocation(compProg_, "uN");
        compLocStride_ = gl.GetUniformLocation(compProg_, "uStride");
        gl.GenBuffers(1, &ssboIn_);
        gl.GenBuffers(1, &ssboOut_);
        computeReady_ = true;
        AppLog::add("ui", "INFO", "OpenGL GPU compute shader ready (%s)", versionStr_.c_str());
    }

    void destroyAll() {
        if (ctx_) SDL_GL_MakeCurrent(win_, ctx_);
        if (gl.DeleteBuffers) {
            if (ssboIn_) gl.DeleteBuffers(1, &ssboIn_);
            if (ssboOut_) gl.DeleteBuffers(1, &ssboOut_);
            if (vbo_) gl.DeleteBuffers(1, &vbo_);
            if (pbo_[0]) { gl.DeleteBuffers(1, &pbo_[0]); pbo_[0] = 0; }
            if (pbo_[1]) { gl.DeleteBuffers(1, &pbo_[1]); pbo_[1] = 0; }
        }
        if (gl.DeleteProgram && compProg_) gl.DeleteProgram(compProg_);
        if (gl.DeleteTextures) {
            if (bgTex_) gl.DeleteTextures(1, &bgTex_);
            if (colorTex_) gl.DeleteTextures(1, &colorTex_);
        }
        if (gl.DeleteFramebuffers && fbo_) gl.DeleteFramebuffers(1, &fbo_);
        if (ctx_) { SDL_GL_DeleteContext(ctx_); ctx_ = nullptr; }
        if (win_) { SDL_DestroyWindow(win_); win_ = nullptr; }
        ready_ = false;
    }

public:
    bool init() { return initContext(); }

private:
    typedef const unsigned char *(*PFN_glGetStringi)(GLenum, GLuint);

    GpuDeviceInfo dev_;
    GlApi gl;
    SDL_Window *win_ = nullptr;
    SDL_GLContext ctx_ = nullptr;
    bool ready_ = false;
    std::string versionStr_, rendererStr_, backendInfo_;
    GLuint colorTex_ = 0, fbo_ = 0, bgTex_ = 0, vbo_ = 0;
    int w_ = 256, h_ = 256, bgW_ = 0, bgH_ = 0;
    int allocW_ = 0, allocH_ = 0;
    bool computeReady_ = false;
    GLuint compProg_ = 0, ssboIn_ = 0, ssboOut_ = 0;
    GLint compLocN_ = -1, compLocStride_ = -1;
    size_t ssboInCap_ = 0, ssboOutCap_ = 0, vboCap_ = 0;
    GLuint pbo_[2] = { 0, 0 };
    bool pboPrimed_ = false;
    int pboCur_ = 0;
    std::vector<uint8_t> readbackRaw_;
};

void GlRenderer::bindColorPointer(GLintptr offset)
{
    typedef void (*PFN_ColorPtr)(GLint, GLenum, GLsizei, const void *);
    static PFN_ColorPtr fn = reinterpret_cast<PFN_ColorPtr>(SDL_GL_GetProcAddress("glColorPointer"));
    if (fn) fn(4, GL_FLOAT_C(), 32, (const void *)offset);
}

} // namespace

std::unique_ptr<Renderer> createGlRenderer(const GpuDeviceInfo &dev)
{
    auto r = std::make_unique<GlRenderer>(dev);
    if (!r->init()) return nullptr;
    return r;
}

} // namespace FT2Gpu
