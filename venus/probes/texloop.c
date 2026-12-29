// Spike: upload mipmapped textures the way darkplaces does, read every level back, count the bad ones.
// Usage: texloop [rounds] [textures per round] [seconds limit]
// Each bad level is read again: "stuck" = the texture is wrong, "readback" = only the first read was.
#define GL_GLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAXW 256
static uint32_t buf[MAXW * MAXW], back[MAXW * MAXW];
static const int sizes[][2] = { {64,64}, {128,128}, {256,256}, {128,64}, {64,32}, {32,128}, {16,16}, {256,64} };
#define NSIZES (int)(sizeof sizes / sizeof sizes[0])

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

/* Unique per round, texture, level and position. Opaque, so GL_RGB and GL_RGBA compare alike. */
static uint32_t texel(uint32_t seed, int l, int x, int y) {
    uint32_t h = (seed * 16u + l) * 2654435761u ^ (uint32_t)(y * MAXW + x) * 0x85ebca6bu;
    h ^= h >> 15; h *= 0xc2b2ae35u; h ^= h >> 13;
    return 0xff000000u | (h & 0xffffff);
}
static int lv(int s, int l) { return s >> l ? s >> l : 1; }

static GLuint prog, fbo, white;
static GLint uLevel;
static GLuint shader(GLenum t, const char *s) {
    GLuint o = glCreateShader(t); GLint ok;
    glShaderSource(o, 1, &s, NULL); glCompileShader(o);
    glGetShaderiv(o, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[500]; glGetShaderInfoLog(o, 500, NULL, log); printf("shader: %s\n", log); exit(2); }
    return o;
}

/* Copy one level to a colour target by sampling it, then read that. This is what a draw sees. */
static void read_draw(GLuint tex, int l, int w, int h) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, w, h);
    glUseProgram(prog);
    glUniform1i(uLevel, l);
    glBindTexture(GL_TEXTURE_2D, tex);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, back);
}

static int count_bad(uint32_t seed, int l, int w, int h, int *fx, int *fy, uint32_t *got) {
    int bad = 0;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
        if ((back[y * w + x] | 0xff000000u) != texel(seed, l, x, y)) {
            if (!bad++) { *fx = x; *fy = y; *got = back[y * w + x]; }
        }
    return bad;
}

/* Which upload do the wrong pixels belong to? */
static void owner(int r, int ntex, int w, int h, char *out) {
    int n = w * h < 4 ? w * h : 4;
    if (!(back[0] & 0xffffff) && !(back[n - 1] & 0xffffff)) { strcpy(out, "zeros"); return; }
    if (back[0] == 0x5a5a5a5au || back[0] == 0xff5a5a5au) { strcpy(out, "overwritten buffer"); return; }
    for (int q = r; q >= 0; q--) for (int i = 0; i < ntex; i++) for (int l = 0; l < 9; l++) {
        int ok = 1, ow = lv(sizes[i % NSIZES][0], l);
        for (int k = 0; k < n && ok; k++)
            ok = (back[k] | 0xff000000u) == texel(q * 100003u + i + 1, l, k % ow, k / ow) ||
                 (back[k] | 0xff000000u) == texel(q * 100003u + i + 1, l, k % w, k / w);
        if (ok) { sprintf(out, "round %d tex %d level %d", q, i, l); return; }
    }
    strcpy(out, "unknown");
}

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 10, ntex = argc > 2 ? atoi(argv[2]) : 100;
    double limit = argc > 3 ? atof(argv[3]) : 60, t0 = now();
    setvbuf(stdout, NULL, _IOLBF, 0);
    alarm((unsigned)limit + 5);
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (void *)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay dpy = gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    if (!eglInitialize(dpy, NULL, NULL)) { printf("eglInitialize failed\n"); return 2; }
    eglBindAPI(EGL_OPENGL_API);
    EGLContext c = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, NULL);
    if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, c)) { printf("no context\n"); return 2; }
    printf("renderer: %s\n", glGetString(GL_RENDERER));

    prog = glCreateProgram();
    glAttachShader(prog, shader(GL_VERTEX_SHADER, "#version 130\nvoid main(){vec2 p=vec2((gl_VertexID&1)*4-1,(gl_VertexID&2)*2-1);gl_Position=vec4(p,0,1);}"));
    glAttachShader(prog, shader(GL_FRAGMENT_SHADER, "#version 130\nuniform sampler2D t;uniform int l;out vec4 c;void main(){c=texelFetch(t,ivec2(gl_FragCoord.xy),l);}"));
    glLinkProgram(prog);
    uLevel = glGetUniformLocation(prog, "l");
    glGenTextures(1, &white);
    glBindTexture(GL_TEXTURE_2D, white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, MAXW, MAXW, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, white, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { printf("fbo incomplete\n"); return 2; }

    GLuint *tex = calloc(ntex, sizeof *tex);
    long levels = 0, stuck = 0, transient = 0, badtex = 0, texs = 0, shown = 0, imgbad = 0;
    int r;
    for (r = 0; r < rounds && now() - t0 < limit; r++) {
        glGenTextures(ntex, tex);
        for (int i = 0; i < ntex; i++) {
            int W = sizes[i % NSIZES][0], H = sizes[i % NSIZES][1];
            uint32_t seed = r * 100003u + i + 1;
            glBindTexture(GL_TEXTURE_2D, tex[i]);
            for (int l = 0;; l++) {
                int w = lv(W, l), h = lv(H, l);
                for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) buf[y * w + x] = texel(seed, l, x, y);
                glTexImage2D(GL_TEXTURE_2D, l, i & 1 ? GL_RGB : GL_RGBA, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, buf);
                /* the next level reuses the buffer, as darkplaces does */
                memset(buf, 0x5a, (size_t)w * h * 4);
                if (w == 1 && h == 1) break;
            }
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            /* some textures get used while others still load */
            if (i % 7 == 3) read_draw(tex[i / 2], 0, 8, 8);
        }
        for (int i = 0; i < ntex; i++) {
            int W = sizes[i % NSIZES][0], H = sizes[i % NSIZES][1], tb = 0;
            uint32_t seed = r * 100003u + i + 1;
            for (int l = 0;; l++) {
                int w = lv(W, l), h = lv(H, l), fx = 0, fy = 0; uint32_t got = 0;
                read_draw(tex[i], l, w, h);
                int b = count_bad(seed, l, w, h, &fx, &fy, &got);
                if (b) {
                    int x2, y2; uint32_t g2;
                    glFinish();
                    read_draw(tex[i], l, w, h);
                    int b2 = count_bad(seed, l, w, h, &x2, &y2, &g2);
                    char own[64] = "-";
                    if (b2) owner(r, ntex, w, h, own);
                    /* a third view, without a draw */
                    memset(back, 0, (size_t)w * h * 4);
                    glBindTexture(GL_TEXTURE_2D, tex[i]);
                    glGetTexImage(GL_TEXTURE_2D, l, GL_BGRA, GL_UNSIGNED_BYTE, back);
                    int b3 = count_bad(seed, l, w, h, &x2, &y2, &g2);
                    if (b3) imgbad++;
                    if (b2) { stuck++; tb = 1; } else transient++;
                    if (shown++ < 25)
                        printf("BAD round %d tex %d (%s) %dx%d level %d: %d/%d wrong, again %d, getteximage %d; has %s; got %08x want %08x\n",
                               r, i, i & 1 ? "RGB" : "RGBA", w, h, l, b, w * h, b2, b3, own, got, texel(seed, l, fx, fy));
                }
                levels++;
                if (w == 1 && h == 1) break;
            }
            texs++; badtex += tb;
        }
        glDeleteTextures(ntex, tex);
    }
    printf("RESULT rounds %d textures %ld bad %ld | levels %ld stuck %ld readback-only %ld getteximage %ld | glerr %x | %.1fs\n",
           r, texs, badtex, levels, stuck, transient, imgbad, glGetError(), now() - t0);
    eglTerminate(dpy);
    return stuck || transient;
}
