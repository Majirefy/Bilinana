#include "banana_drm.h"

#include <algorithm>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <xf86drmMode.h>

#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#include "core.h"
#include "gles_layer.h"

namespace duo { int bananaMpvRender(mpv_render_context* rc, int w, int h); }

namespace {
// The UI canvas is always authored as two logical 1024x768 screens, even on
// RG DS where the physical panels are 640x480. GL layers and software frames
// are in this logical space and are scaled onto the detected panel mode.
constexpr int kLogicalW = 1024;
constexpr int kLogicalH = 768;
}  // namespace

static int xioctl(int fd, unsigned long req, void* arg) {
  int r;
  do r = ioctl(fd, req, arg); while (r < 0 && (errno == EINTR || errno == EAGAIN));
  return r;
}

BananaDrm::BananaDrm() = default;
BananaDrm::~BananaDrm() { shutdown(); }

bool BananaDrm::findPanels(int wantW, int wantH) {
  struct drm_mode_card_res res;
  uint32_t conns[32];
  memset(&res, 0, sizeof res);
  if (xioctl(fd_, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) return false;
  if (res.count_connectors > 32) res.count_connectors = 32;
  res.connector_id_ptr = (uint64_t)(uintptr_t)conns;
  res.count_fbs = res.count_crtcs = res.count_encoders = 0;
  if (xioctl(fd_, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) return false;
  int found = 0;
  for (uint32_t i = 0; i < res.count_connectors; ++i) {
    struct drm_mode_get_connector c;
    memset(&c, 0, sizeof c);
    c.connector_id = conns[i];
    if (xioctl(fd_, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0) continue;
    if (c.connection != 1 || !c.encoder_id || c.connector_type != DRM_MODE_CONNECTOR_DSI) continue;
    struct drm_mode_get_encoder e;
    memset(&e, 0, sizeof e);
    e.encoder_id = c.encoder_id;
    if (xioctl(fd_, DRM_IOCTL_MODE_GETENCODER, &e) < 0 || !e.crtc_id) continue;
    struct drm_mode_crtc cr;
    memset(&cr, 0, sizeof cr);
    cr.crtc_id = e.crtc_id;
    if (xioctl(fd_, DRM_IOCTL_MODE_GETCRTC, &cr) < 0 || !cr.mode_valid) continue;
    Panel* dst = c.connector_type_id == 2 ? &top_ : (c.connector_type_id == 1 ? &bottom_ : nullptr);
    if (!dst || dst->conn) continue;
    dst->conn = conns[i];
    dst->crtc = e.crtc_id;
    dst->w = cr.mode.hdisplay;
    dst->h = cr.mode.vdisplay;
    if (dst->w != (uint32_t)wantW || dst->h != (uint32_t)wantH) {
      fq::logWarn("banana drm: DSI-%u mode %ux%u != expected %dx%d", c.connector_type_id, dst->w, dst->h,
                  wantW, wantH);
    }
    found++;
    fq::logInfo("banana drm: DSI-%u %ux%u crtc=%u", c.connector_type_id, dst->w, dst->h, dst->crtc);
  }
  return found == 2;
}

bool BananaDrm::makeBuffers(Panel& p) {
  for (int k = 0; k < 2; ++k) {
    struct drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof cd);
    cd.width = p.w; cd.height = p.h; cd.bpp = 32;
    if (xioctl(fd_, DRM_IOCTL_MODE_CREATE_DUMB, &cd) < 0) return false;
    p.buf[k].handle = cd.handle;
    p.buf[k].pitch = cd.pitch;
    p.buf[k].size = cd.size;
    struct drm_mode_fb_cmd fb;
    memset(&fb, 0, sizeof fb);
    fb.width = p.w; fb.height = p.h; fb.pitch = cd.pitch; fb.bpp = 32; fb.depth = 24; fb.handle = cd.handle;
    if (xioctl(fd_, DRM_IOCTL_MODE_ADDFB, &fb) < 0) return false;
    p.buf[k].fb = fb.fb_id;
    struct drm_mode_map_dumb md;
    memset(&md, 0, sizeof md);
    md.handle = cd.handle;
    if (xioctl(fd_, DRM_IOCTL_MODE_MAP_DUMB, &md) < 0) return false;
    p.buf[k].map = (uint8_t*)mmap(nullptr, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, md.offset);
    if (p.buf[k].map == MAP_FAILED) { p.buf[k].map = nullptr; return false; }
    memset(p.buf[k].map, 0, cd.size);
  }
  return true;
}

bool BananaDrm::setMode(Panel& p, int idx) {
  struct drm_mode_crtc sc;
  memset(&sc, 0, sizeof sc);
  sc.crtc_id = p.crtc;
  sc.fb_id = p.buf[idx].fb;
  sc.set_connectors_ptr = (uint64_t)(uintptr_t)&p.conn;
  sc.count_connectors = 1;
  struct drm_mode_crtc cur;
  memset(&cur, 0, sizeof cur);
  cur.crtc_id = p.crtc;
  if (xioctl(fd_, DRM_IOCTL_MODE_GETCRTC, &cur) < 0 || !cur.mode_valid) return false;
  sc.mode = cur.mode;
  sc.mode_valid = 1;
  if (xioctl(fd_, DRM_IOCTL_MODE_SETCRTC, &sc) < 0) {
    fq::logWarn("banana drm: SETCRTC %u: %s", p.crtc, strerror(errno));
    return false;
  }
  p.front = idx;
  p.first = false;
  return true;
}

bool BananaDrm::waitFlip() {
  struct pollfd pf = {fd_, POLLIN, 0};
  if (poll(&pf, 1, 100) <= 0) return false;
  char ev[512];
  ssize_t n = read(fd_, ev, sizeof ev);
  return n > 0;
}

bool BananaDrm::flip(Panel& p, uint32_t fb, bool wait) {
  if (p.first) {
    struct drm_mode_crtc sc;
    memset(&sc, 0, sizeof sc);
    sc.crtc_id = p.crtc;
    sc.fb_id = fb;
    sc.set_connectors_ptr = (uint64_t)(uintptr_t)&p.conn;
    sc.count_connectors = 1;
    struct drm_mode_crtc cur;
    memset(&cur, 0, sizeof cur);
    cur.crtc_id = p.crtc;
    if (xioctl(fd_, DRM_IOCTL_MODE_GETCRTC, &cur) < 0 || !cur.mode_valid) return false;
    sc.mode = cur.mode;
    sc.mode_valid = 1;
    if (xioctl(fd_, DRM_IOCTL_MODE_SETCRTC, &sc) < 0) return false;
    p.first = false;
    return true;
  }
  struct drm_mode_crtc_page_flip pf;
  memset(&pf, 0, sizeof pf);
  pf.crtc_id = p.crtc;
  pf.fb_id = fb;
  pf.flags = DRM_MODE_PAGE_FLIP_EVENT;
  if (xioctl(fd_, DRM_IOCTL_MODE_PAGE_FLIP, &pf) < 0) {
    fq::logWarn("banana drm: page flip %u: %s", p.crtc, strerror(errno));
    return false;
  }
  return wait ? waitFlip() : true;
}

bool BananaDrm::initEgl() {
  EGLDisplay dpy = EGL_NO_DISPLAY;
  struct gbm_device* gbm = gbm_create_device(fd_);
  if (!gbm) return false;
  dpy = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, nullptr);
  if (dpy == EGL_NO_DISPLAY) return false;
  EGLint maj = 0, min = 0;
  if (!eglInitialize(dpy, &maj, &min)) return false;
  EGLint ca[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                 EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
  EGLConfig cfg = nullptr;
  EGLint n = 0;
  if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1) return false;
  EGLint xa[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa);
  if (ctx == EGL_NO_CONTEXT) return false;
  struct gbm_surface* surf = gbm_surface_create(gbm, top_.w, top_.h, GBM_FORMAT_XRGB8888,
                                                GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
  if (!surf) return false;
  EGLSurface es = eglCreateWindowSurface(dpy, cfg, surf, nullptr);
  if (es == EGL_NO_SURFACE) return false;
  if (!eglMakeCurrent(dpy, es, es, ctx)) return false;
  eglSwapInterval(dpy, 0);
  gbm_ = gbm; gbmSurf_ = surf; eglDpy_ = dpy; eglCtx_ = ctx; eglSurf_ = es;
  return true;
}

bool BananaDrm::initEglBottom() {
  if (!eglDpy_ || !gbm_ || !bottom_.w || !bottom_.h) return false;
  EGLDisplay dpy = (EGLDisplay)eglDpy_;
  EGLint ca[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                 EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
  EGLConfig cfg = nullptr;
  EGLint n = 0;
  if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1) return false;
  struct gbm_surface* surf = gbm_surface_create((struct gbm_device*)gbm_, bottom_.w, bottom_.h,
                                                GBM_FORMAT_XRGB8888,
                                                GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
  if (!surf) return false;
  EGLSurface es = eglCreateWindowSurface(dpy, cfg, surf, nullptr);
  if (es == EGL_NO_SURFACE) {
    gbm_surface_destroy(surf);
    return false;
  }
  EGLint xa[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa);
  if (ctx == EGL_NO_CONTEXT) {
    eglDestroySurface(dpy, es);
    gbm_surface_destroy(surf);
    return false;
  }
  gbmSurfBottom_ = surf;
  eglSurfBottom_ = es;
  eglCtxBottom_ = ctx;
  fq::logInfo("banana drm: bottom EGL/GBM ready %ux%u", bottom_.w, bottom_.h);
  return true;
}

bool BananaDrm::probeBottomGL(int seconds) {
  if (!eglDpy_ || !eglSurfBottom_ || !eglCtxBottom_ || !gbmSurfBottom_) return false;
  EGLDisplay dpy = (EGLDisplay)eglDpy_;
  if (!eglMakeCurrent(dpy, (EGLSurface)eglSurfBottom_, (EGLSurface)eglSurfBottom_,
                      (EGLContext)eglCtxBottom_)) {
    fq::logWarn("banana drm: bottom eglMakeCurrent failed");
    return false;
  }
  eglSwapInterval(dpy, 0);
  glViewport(0, 0, (int)bottom_.w, (int)bottom_.h);
  glClearColor(0.98f, 0.45f, 0.60f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  if (!eglSwapBuffers(dpy, (EGLSurface)eglSurfBottom_)) {
    fq::logWarn("banana drm: bottom eglSwapBuffers failed");
    return false;
  }
  struct gbm_bo* bo = gbm_surface_lock_front_buffer((struct gbm_surface*)gbmSurfBottom_);
  if (!bo) return false;
  uint32_t stride = gbm_bo_get_stride(bo);
  uint32_t handle = gbm_bo_get_handle(bo).u32;
  uint32_t fb = 0;
  if (drmModeAddFB(fd_, bottom_.w, bottom_.h, 24, 32, stride, handle, &fb) != 0) {
    gbm_surface_release_buffer((struct gbm_surface*)gbmSurfBottom_, bo);
    return false;
  }
  bool ok = flip(bottom_, fb);
  fq::logInfo("banana drm: bottom GL probe flip=%d fb=%u", ok ? 1 : 0, fb);
  if (seconds > 0) sleep(seconds);
  uint32_t id = fb;
  xioctl(fd_, DRM_IOCTL_MODE_RMFB, &id);
  gbm_surface_release_buffer((struct gbm_surface*)gbmSurfBottom_, bo);
  return ok;
}

static GLuint bdShader(GLenum type, const char* src) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512];
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    fq::logWarn("banana drm: shader: %s", log);
    glDeleteShader(s);
    return 0;
  }
  return s;
}

bool BananaDrm::presentBottomGles(const duo::GlesLayer& chrome, const duo::GlesLayer& cards,
                                  int cardsX, int cardsY, int cardsW, int cardsH,
                                  int scrollY, bool wait, const duo::GlesLayer* overlay) {
  if (!eglDpy_ || !eglSurfBottom_ || !eglCtxBottom_ || !chrome.valid()) return false;
  EGLDisplay dpy = (EGLDisplay)eglDpy_;
  EGLSurface surf = (EGLSurface)eglSurfBottom_;
  if (!eglMakeCurrent(dpy, surf, surf, (EGLContext)eglCtxBottom_)) return false;
  eglSwapInterval(dpy, 0);
  if (!glBottomReady_) {
    const char* vs = "attribute vec2 aPos; attribute vec2 aUV; varying vec2 vUV;"
                     "void main(){vUV=aUV;gl_Position=vec4(aPos,0.0,1.0);}";
    const char* fs = "precision mediump float; varying vec2 vUV; uniform sampler2D uTex;"
                     "void main(){gl_FragColor=texture2D(uTex,vUV);}";
    GLuint v = bdShader(GL_VERTEX_SHADER, vs);
    GLuint f = bdShader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return false;
    GLuint p = glCreateProgram();
    glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p);
    glDeleteShader(v); glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) return false;
    glProgram_ = p;
    glGenTextures(3, glTex_);
    for (int i = 0; i < 3; ++i) {
      glBindTexture(GL_TEXTURE_2D, glTex_[i]);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBottomReady_ = true;
  }
  glUseProgram(glProgram_);
  glDisable(GL_BLEND);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  auto upload = [&](int idx, const duo::GlesLayer& l) {
    if (!l.valid()) return;
    if (glTexVersion_[idx] == l.version) return;
    glBindTexture(GL_TEXTURE_2D, glTex_[idx]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, l.w, l.h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 l.rgba.data());
    glTexVersion_[idx] = l.version;
  };
  upload(0, chrome);
  upload(1, cards);
  if (overlay) upload(2, *overlay);
  glViewport(0, 0, (int)bottom_.w, (int)bottom_.h);
  glClearColor(0.05f, 0.05f, 0.06f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  GLint pos = glGetAttribLocation(glProgram_, "aPos");
  GLint uv = glGetAttribLocation(glProgram_, "aUV");
  GLint tex = glGetUniformLocation(glProgram_, "uTex");
  glUniform1i(tex, 0);
  glEnableVertexAttribArray(pos);
  glEnableVertexAttribArray(uv);
  // All layer geometry is in logical 1024x768 screen coordinates; the GL
  // viewport is the physical panel (640x480 on RG DS), so normalizing by the
  // logical size scales every layer/position to the panel automatically.
  auto quad = [&](GLuint texture, int dx, int dy, int dw, int dh,
                  float u0, float v0, float u1, float v1) {
    if (dw <= 0 || dh <= 0) return;
    glBindTexture(GL_TEXTURE_2D, texture);
    float x0 = 2.0f * dx / kLogicalW - 1.0f;
    float x1 = 2.0f * (dx + dw) / kLogicalW - 1.0f;
    float y0 = 1.0f - 2.0f * dy / kLogicalH;
    float y1 = 1.0f - 2.0f * (dy + dh) / kLogicalH;
    GLfloat verts[] = {
        x0, y0, u0, v0,  x1, y0, u1, v0,  x1, y1, u1, v1,
        x0, y0, u0, v0,  x1, y1, u1, v1,  x0, y1, u0, v1,
    };
    glVertexAttribPointer(pos, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), verts);
    glVertexAttribPointer(uv, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), verts + 2);
    glDrawArrays(GL_TRIANGLES, 0, 6);
  };
  quad(glTex_[0], 0, 0, kLogicalW, kLogicalH, 0, 0, 1, 1);
  if (cards.valid()) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    int maxH = kLogicalH - cardsY;
    if (cardsH > maxH) cardsH = maxH;
    if (cardsH > cards.h - scrollY) cardsH = cards.h - scrollY;
    if (cardsH > 0) {
      float v0 = (float)scrollY / cards.h;
      float v1 = (float)(scrollY + cardsH) / cards.h;
      quad(glTex_[1], cardsX, cardsY, cardsW, cardsH, 0, v0, 1, v1);
    }
    glDisable(GL_BLEND);
  }
  if (overlay && overlay->valid()) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    quad(glTex_[2], 0, 0, kLogicalW, kLogicalH, 0, 0, 1, 1);
    glDisable(GL_BLEND);
  }
  glDisableVertexAttribArray(pos);
  glDisableVertexAttribArray(uv);
  if (const char* dumpPath = getenv("BILIRGDS_GLES_DUMP")) {
    std::vector<unsigned char> px(static_cast<size_t>(bottom_.w) * bottom_.h * 4);
    glReadPixels(0, 0, (int)bottom_.w, (int)bottom_.h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    FILE* f = fopen(dumpPath, "wb");
    if (f) {
      fprintf(f, "P6\n%u %u\n255\n", bottom_.w, bottom_.h);
      for (int yy = (int)bottom_.h - 1; yy >= 0; --yy) {
        const unsigned char* row = px.data() + static_cast<size_t>(yy) * bottom_.w * 4;
        for (uint32_t xx = 0; xx < bottom_.w; ++xx) fwrite(row + xx * 4, 1, 3, f);
      }
      fclose(f);
      fq::logInfo("banana drm: dumped bottom GL frame %s", dumpPath);
    }
  }
  if (!eglSwapBuffers(dpy, surf)) return false;
  struct gbm_bo* bo = gbm_surface_lock_front_buffer((struct gbm_surface*)gbmSurfBottom_);
  if (!bo) return false;
  uint32_t stride = gbm_bo_get_stride(bo);
  uint32_t handle = gbm_bo_get_handle(bo).u32;
  uint32_t fb = 0;
  if (drmModeAddFB(fd_, bottom_.w, bottom_.h, 24, 32, stride, handle, &fb) != 0) {
    gbm_surface_release_buffer((struct gbm_surface*)gbmSurfBottom_, bo);
    return false;
  }
  bool ok = flip(bottom_, fb, wait);
  static int frames = 0;
  if ((frames++ % 60) == 0) {
    fq::logInfo("banana drm: bottom gles frame=%d ok=%d chrome=%dx%d cards=%dx%d scroll=%d",
                frames, ok ? 1 : 0, chrome.w, chrome.h, cards.w, cards.h, scrollY);
  }
  if (fbBottomPrev_) {
    uint32_t old = fbBottomPrev_;
    xioctl(fd_, DRM_IOCTL_MODE_RMFB, &old);
  }
  if (boBottomPrev_)
    gbm_surface_release_buffer((struct gbm_surface*)gbmSurfBottom_, (struct gbm_bo*)boBottomPrev_);
  fbBottomPrev_ = fb;
  boBottomPrev_ = bo;
  return ok;
}

bool BananaDrm::presentTopGles(const duo::GlesLayer& top, bool wait) {
  if (!eglDpy_ || !eglSurf_ || !eglCtx_ || !top.valid()) return false;
  EGLDisplay dpy = (EGLDisplay)eglDpy_;
  EGLSurface surf = (EGLSurface)eglSurf_;
  if (!eglMakeCurrent(dpy, surf, surf, (EGLContext)eglCtx_)) return false;
  eglSwapInterval(dpy, 0);
  if (!glTopReady_) {
    const char* vs = "attribute vec2 aPos; attribute vec2 aUV; varying vec2 vUV;"
                     "void main(){vUV=aUV;gl_Position=vec4(aPos,0.0,1.0);}";
    const char* fs = "precision mediump float; varying vec2 vUV; uniform sampler2D uTex;"
                     "void main(){gl_FragColor=texture2D(uTex,vUV);}";
    GLuint v = bdShader(GL_VERTEX_SHADER, vs);
    GLuint f = bdShader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return false;
    GLuint p = glCreateProgram();
    glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p);
    glDeleteShader(v); glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) return false;
    glTopProgram_ = p;
    glGenTextures(1, &glTopTex_);
    glBindTexture(GL_TEXTURE_2D, glTopTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTopReady_ = true;
  }
  glUseProgram(glTopProgram_);
  glDisable(GL_BLEND);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  if (glTopTexVersion_ != top.version) {
    glBindTexture(GL_TEXTURE_2D, glTopTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, top.w, top.h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 top.rgba.data());
    glTopTexVersion_ = top.version;
  }
  glViewport(0, 0, (int)top_.w, (int)top_.h);
  glClearColor(0.02f, 0.02f, 0.03f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  GLint pos = glGetAttribLocation(glTopProgram_, "aPos");
  GLint uv = glGetAttribLocation(glTopProgram_, "aUV");
  glUniform1i(glGetUniformLocation(glTopProgram_, "uTex"), 0);
  glEnableVertexAttribArray(pos);
  glEnableVertexAttribArray(uv);
  glBindTexture(GL_TEXTURE_2D, glTopTex_);
  // The top cache is W x (PANEL + APPBAR_H); only the logical panel part is
  // visible (768 rows), then scaled to the physical panel by the viewport.
  float v1 = (float)kLogicalH / (float)top.h;
  GLfloat verts[] = {
      -1, 1, 0, 0,  1, 1, 1, 0,  1, -1, 1, v1,
      -1, 1, 0, 0,  1, -1, 1, v1,  -1, -1, 0, v1,
  };
  glVertexAttribPointer(pos, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), verts);
  glVertexAttribPointer(uv, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), verts + 2);
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glDisableVertexAttribArray(pos);
  glDisableVertexAttribArray(uv);
  if (!eglSwapBuffers(dpy, surf)) return false;
  struct gbm_bo* bo = gbm_surface_lock_front_buffer((struct gbm_surface*)gbmSurf_);
  if (!bo) return false;
  uint32_t stride = gbm_bo_get_stride(bo);
  uint32_t handle = gbm_bo_get_handle(bo).u32;
  uint32_t fb = 0;
  if (drmModeAddFB(fd_, top_.w, top_.h, 24, 32, stride, handle, &fb) != 0) {
    gbm_surface_release_buffer((struct gbm_surface*)gbmSurf_, bo);
    return false;
  }
  bool ok = flip(top_, fb, wait);
  if (fbTopGlesPrev_) {
    uint32_t old = fbTopGlesPrev_;
    xioctl(fd_, DRM_IOCTL_MODE_RMFB, &old);
  }
  if (boTopGlesPrev_)
    gbm_surface_release_buffer((struct gbm_surface*)gbmSurf_, (struct gbm_bo*)boTopGlesPrev_);
  fbTopGlesPrev_ = fb;
  boTopGlesPrev_ = bo;
  static int frames = 0;
  if ((frames++ % 60) == 0)
    fq::logInfo("banana drm: top gles frame=%d ok=%d", frames, ok ? 1 : 0);
  return ok;
}

bool BananaDrm::init(int panelW, int panelH) {
  fd_ = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
  if (fd_ < 0) { fq::logWarn("banana drm: open: %s", strerror(errno)); return false; }
  if (!findPanels(panelW, panelH)) { fq::logWarn("banana drm: two DSI panels not found"); return false; }
  // EGL/GBM must be initialized before taking DRM master (BananaOS's kernel rejects
  // a later EGL surface while this fd is master).
  if (!initEgl()) { fq::logWarn("banana drm: EGL init failed"); return false; }
  if (!initEglBottom()) { fq::logWarn("banana drm: bottom EGL init failed"); return false; }
  if (xioctl(fd_, DRM_IOCTL_SET_MASTER, 0) < 0) {
    fq::logWarn("banana drm: SET_MASTER: %s", strerror(errno));
    return false;
  }
  if (!makeBuffers(top_) || !makeBuffers(bottom_)) return false;
  if (!setMode(top_, 0) || !setMode(bottom_, 0)) return false;
  fq::logInfo("banana drm: ready top DSI-2 %ux%u bottom DSI-1 %ux%u", top_.w, top_.h, bottom_.w, bottom_.h);
  return true;
}

bool BananaDrm::presentUI(const void* pixels, int pitch, int w, int h, bool includeTop,
                          bool includeBottom, bool wait) {
  if (fd_ < 0 || !pixels || w <= 0 || h <= 0 || (h % 2) != 0) return false;
  const int logicalH = h / 2;  // logical height of one screen (768)
  auto blit = [&](Panel& p, int y0) {
    int back = p.front ^ 1;
    const uint8_t* base = (const uint8_t*)pixels;
    uint8_t* dst = p.buf[back].map;
    if ((int)p.w == w && (int)p.h == logicalH) {
      for (int y = 0; y < (int)p.h; ++y) {
        const uint8_t* src = base + (size_t)(y0 + y) * pitch;
        memcpy(dst + (size_t)y * p.buf[back].pitch, src, (size_t)p.w * 4);
      }
      return;
    }
    // Downscale the logical screen (1024x768) onto the physical panel
    // (640x480 on RG DS, exactly 5/8). Bilinear sampling keeps text readable.
    std::vector<int> x0(p.w), x1(p.w);
    std::vector<float> tx(p.w);
    for (int x = 0; x < (int)p.w; ++x) {
      float fx = (x + 0.5f) * (float)w / (float)p.w - 0.5f;
      if (fx < 0) fx = 0;
      int i0 = (int)fx;
      if (i0 >= w - 1) { i0 = w - 1; fx = (float)i0; }
      x0[x] = i0;
      x1[x] = std::min(i0 + 1, w - 1);
      tx[x] = fx - i0;
    }
    for (int y = 0; y < (int)p.h; ++y) {
      float fy = (y + 0.5f) * (float)logicalH / (float)p.h - 0.5f;
      if (fy < 0) fy = 0;
      int j0 = (int)fy;
      if (j0 >= logicalH - 1) { j0 = logicalH - 1; fy = (float)j0; }
      int j1 = std::min(j0 + 1, logicalH - 1);
      float wy = fy - j0;
      const uint8_t* r0 = base + (size_t)(y0 + j0) * pitch;
      const uint8_t* r1 = base + (size_t)(y0 + j1) * pitch;
      uint8_t* drow = dst + (size_t)y * p.buf[back].pitch;
      for (int x = 0; x < (int)p.w; ++x) {
        float wx = tx[x];
        const uint8_t* a = r0 + (size_t)x0[x] * 4;
        const uint8_t* b = r0 + (size_t)x1[x] * 4;
        const uint8_t* c = r1 + (size_t)x0[x] * 4;
        const uint8_t* d = r1 + (size_t)x1[x] * 4;
        float w00 = (1 - wx) * (1 - wy), w10 = wx * (1 - wy);
        float w01 = (1 - wx) * wy, w11 = wx * wy;
        uint8_t* o = drow + (size_t)x * 4;
        for (int k = 0; k < 4; ++k)
          o[k] = (uint8_t)(a[k] * w00 + b[k] * w10 + c[k] * w01 + d[k] * w11 + 0.5f);
      }
    }
  };
  if (includeTop) {
    int back = top_.front ^ 1;
    blit(top_, 0);
    if (!flip(top_, top_.buf[back].fb, wait)) return false;
    top_.front = back;
    topIsVideo_ = false;
  }
  if (!includeBottom) return true;
  int bback = bottom_.front ^ 1;
  blit(bottom_, logicalH);
  if (!flip(bottom_, bottom_.buf[bback].fb, wait)) return false;
  bottom_.front = bback;
  return true;
}

bool BananaDrm::presentVideo(mpv_render_context* rc) {
  if (!rc || !eglDpy_) return false;
  // The bottom GL compositor makes its context current; video rendering must
  // explicitly return to the top context before libmpv's GL callback.
  if (!eglMakeCurrent((EGLDisplay)eglDpy_, (EGLSurface)eglSurf_, (EGLSurface)eglSurf_,
                      (EGLContext)eglCtx_)) {
    return false;
  }
  if (duo::bananaMpvRender(rc, (int)top_.w, (int)top_.h) != 0) return false;
  if (!eglSwapBuffers((EGLDisplay)eglDpy_, (EGLSurface)eglSurf_)) return false;
  struct gbm_bo* bo = gbm_surface_lock_front_buffer((struct gbm_surface*)gbmSurf_);
  if (!bo) return false;
  uint32_t stride = gbm_bo_get_stride(bo);
  uint32_t handle = gbm_bo_get_handle(bo).u32;
  uint32_t fb = 0;
  if (drmModeAddFB(fd_, top_.w, top_.h, 24, 32, stride, handle, &fb) != 0) {
    gbm_surface_release_buffer((struct gbm_surface*)gbmSurf_, bo);
    return false;
  }
  bool ok = flip(top_, fb);
  topIsVideo_ = true;
  if (fbPrev_) { uint32_t old = fbPrev_; drmModeRmFB(fd_, old); }
  fbPrev_ = fb;
  if (boPrev_) gbm_surface_release_buffer((struct gbm_surface*)gbmSurf_, (struct gbm_bo*)boPrev_);
  boPrev_ = bo;
  return ok;
}

void* BananaDrm::getProcAddress(const char* name) {
  return (void*)eglGetProcAddress(name);
}

void BananaDrm::freeDumb(Panel& p) {
  for (int k = 0; k < 2; ++k) {
    if (p.buf[k].map) munmap(p.buf[k].map, p.buf[k].size);
    if (p.buf[k].fb) { uint32_t id = p.buf[k].fb; xioctl(fd_, DRM_IOCTL_MODE_RMFB, &id); }
    if (p.buf[k].handle) {
      struct drm_mode_destroy_dumb dd;
      memset(&dd, 0, sizeof dd);
      dd.handle = p.buf[k].handle;
      xioctl(fd_, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
    }
  }
  p = Panel{};
}

bool BananaDrm::waitFlips(int count) {
  int seen = 0;
  while (seen < count) {
    struct pollfd pf = {fd_, POLLIN, 0};
    if (poll(&pf, 1, 100) <= 0) return false;
    char ev[512];
    ssize_t n = read(fd_, ev, sizeof ev);
    if (n <= 0) return false;
    int got = 0;
    int off = 0;
    while (off + (int)sizeof(struct drm_event) <= n) {
      const struct drm_event* e = (const struct drm_event*)(ev + off);
      if (e->length < sizeof(struct drm_event)) break;
      ++got;
      off += e->length;
    }
    seen += got > 0 ? got : 1;
  }
  return true;
}

void BananaDrm::shutdown() {
  if (fd_ < 0) return;
  if (boPrev_ && gbmSurf_) gbm_surface_release_buffer((struct gbm_surface*)gbmSurf_, (struct gbm_bo*)boPrev_);
  boPrev_ = nullptr;
  if (fbPrev_) { uint32_t id = fbPrev_; drmModeRmFB(fd_, id); fbPrev_ = 0; }
  if (fbBottomPrev_) { uint32_t id = fbBottomPrev_; xioctl(fd_, DRM_IOCTL_MODE_RMFB, &id); fbBottomPrev_ = 0; }
  if (fbTopGlesPrev_) { uint32_t id = fbTopGlesPrev_; xioctl(fd_, DRM_IOCTL_MODE_RMFB, &id); fbTopGlesPrev_ = 0; }
  if (eglDpy_ && eglCtx_) { eglMakeCurrent((EGLDisplay)eglDpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); }
  if (glBottomReady_) {
    glDeleteTextures(3, glTex_);
    if (glProgram_) glDeleteProgram(glProgram_);
    glBottomReady_ = false;
  }
  if (glTopReady_) {
    glDeleteTextures(1, &glTopTex_);
    if (glTopProgram_) glDeleteProgram(glTopProgram_);
    glTopReady_ = false;
  }
  if (eglSurf_) eglDestroySurface((EGLDisplay)eglDpy_, (EGLSurface)eglSurf_);
  if (eglCtx_) eglDestroyContext((EGLDisplay)eglDpy_, (EGLContext)eglCtx_);
  if (eglDpy_) eglTerminate((EGLDisplay)eglDpy_);
  if (gbmSurf_) gbm_surface_destroy((struct gbm_surface*)gbmSurf_);
  if (gbm_) gbm_device_destroy((struct gbm_device*)gbm_);
  freeDumb(top_);
  freeDumb(bottom_);
  xioctl(fd_, DRM_IOCTL_DROP_MASTER, 0);
  close(fd_);
  fd_ = -1;
}
