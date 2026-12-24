// Regression for deleting an unbound WGL context while its share group remains in use.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <thread>
#include <vector>
#include "renderdoc/api/app/renderdoc_app.h"
#define GL_GLEXT_PROTOTYPES
#include "renderdoc/driver/gl/official/glcorearb.h"
#include "renderdoc/driver/gl/official/wglext.h"

#define CHECK(x)                                                                         \
  do                                                                                     \
  {                                                                                      \
    if(!(x))                                                                             \
    {                                                                                    \
      fprintf(stderr, "Line %d failed: %s (Win32 %lu)\n", __LINE__, #x, GetLastError()); \
      ExitProcess(1);                                                                    \
    }                                                                                    \
  } while(0)

static const wchar_t *windowClass = L"RenderDocWGLRegression";

static HDC MakeDC()
{
  HWND wnd = CreateWindowW(windowClass, L"", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, NULL, NULL,
                           GetModuleHandle(NULL), NULL);
  CHECK(wnd);
  HDC dc = GetDC(wnd);
  PIXELFORMATDESCRIPTOR desc = {sizeof(desc), 1};
  desc.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
  desc.iPixelType = PFD_TYPE_RGBA;
  desc.cColorBits = 32;
  desc.cDepthBits = 24;
  CHECK(SetPixelFormat(dc, ChoosePixelFormat(dc, &desc), &desc));
  return dc;
}

int main(int argc, char **argv)
{
  CHECK(argc == 3);
  HMODULE lib = LoadLibraryA(argv[1]);
  CHECK(lib);
  auto getAPI = (pRENDERDOC_GetAPI)GetProcAddress(lib, "RENDERDOC_GetAPI");
  RENDERDOC_API_1_6_0 *api = NULL;
  CHECK(getAPI && getAPI(eRENDERDOC_API_Version_1_6_0, (void **)&api));
  api->SetCaptureFilePathTemplate(argv[2]);
  api->MaskOverlayBits(0, 0);

  WNDCLASSW wc = {};
  wc.style = CS_OWNDC;
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandle(NULL);
  wc.lpszClassName = windowClass;
  CHECK(RegisterClassW(&wc));
  HDC dc = MakeDC(), other = MakeDC();
  HGLRC boot = wglCreateContext(dc);
  CHECK(boot && wglMakeCurrent(dc, boot));
  auto create = (PFNWGLCREATECONTEXTATTRIBSARBPROC)wglGetProcAddress("wglCreateContextAttribsARB");
  CHECK(create);
  CHECK(wglMakeCurrent(NULL, NULL) && wglDeleteContext(boot));

  const int attribs[] = {WGL_CONTEXT_MAJOR_VERSION_ARB,
                         4,
                         WGL_CONTEXT_MINOR_VERSION_ARB,
                         5,
                         WGL_CONTEXT_PROFILE_MASK_ARB,
                         WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
                         0};
  HGLRC parent = create(dc, NULL, attribs);
  CHECK(parent && wglMakeCurrent(dc, parent));
  HGLRC child = create(other, parent, attribs);
  CHECK(child);
  auto gen = (PFNGLGENBUFFERSPROC)wglGetProcAddress("glGenBuffers");
  auto bind = (PFNGLBINDBUFFERPROC)wglGetProcAddress("glBindBuffer");
  auto data = (PFNGLBUFFERDATAPROC)wglGetProcAddress("glBufferData");
  auto copy = (PFNGLCOPYBUFFERSUBDATAPROC)wglGetProcAddress("glCopyBufferSubData");
  auto read = (PFNGLGETBUFFERSUBDATAPROC)wglGetProcAddress("glGetBufferSubData");
  auto base = (PFNGLBINDBUFFERBASEPROC)wglGetProcAddress("glBindBufferBase");
  auto image = (PFNGLBINDIMAGETEXTUREPROC)wglGetProcAddress("glBindImageTexture");
  auto release = (PFNGLDELETEBUFFERSPROC)wglGetProcAddress("glDeleteBuffers");
  CHECK(gen && bind && data && copy && read && base && image && release);

  // GPU-side writes force capture of initial contents instead of replay of the CPU upload.
  const int size = 512 * 512 * 4;
  std::vector<unsigned char> pixels(size);
  unsigned seed = 5;
  for(auto &p : pixels)
  {
    seed = seed * 1664525U + 1013904223U;
    p = seed >> 24;
  }
  GLuint b[3];
  gen(3, b);
  bind(GL_COPY_READ_BUFFER, b[0]);
  // Keep the staging allocation distinct from the two buffers inspected at replay.
  pixels.resize(size + 4);
  data(GL_COPY_READ_BUFFER, size + 4, pixels.data(), GL_STATIC_DRAW);
  pixels.resize(size);
  bind(GL_COPY_WRITE_BUFFER, b[1]);
  data(GL_COPY_WRITE_BUFFER, size, NULL, GL_STATIC_DRAW);
  copy(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, size);
  base(GL_SHADER_STORAGE_BUFFER, 0, b[1]);
  bind(GL_COPY_READ_BUFFER, b[1]);
  release(1, b);
  bind(GL_COPY_WRITE_BUFFER, b[2]);
  data(GL_COPY_WRITE_BUFFER, size, NULL, GL_STATIC_DRAW);
  GLuint texture;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 512, 512, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  bind(GL_PIXEL_UNPACK_BUFFER, b[1]);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, 512, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  bind(GL_PIXEL_UNPACK_BUFFER, 0);
  glFinish();
  CHECK(glGetError() == GL_NO_ERROR);
  glClear(GL_COLOR_BUFFER_BIT);
  CHECK(SwapBuffers(dc));

  // Keep the worker alive until capture completes. Thread exit would hide a leaked binding.
  HANDLE ready = CreateEvent(NULL, TRUE, FALSE, NULL), done = CreateEvent(NULL, TRUE, FALSE, NULL);
  CHECK(ready && done);
  bool leaked = false;
  std::thread worker([&]() {
    CHECK(wglMakeCurrent(other, child));
    CHECK(wglMakeCurrent(NULL, NULL));
    CHECK(wglDeleteContext(child));
    leaked = wglGetCurrentContext() != NULL || wglGetCurrentDC() != NULL;
    CHECK(SetEvent(ready));
    CHECK(WaitForSingleObject(done, 30000) == WAIT_OBJECT_0);
  });
  CHECK(WaitForSingleObject(ready, 30000) == WAIT_OBJECT_0);
  api->StartFrameCapture(parent, NULL);
  CHECK(api->IsFrameCapturing());
  glClear(GL_COLOR_BUFFER_BIT);
  image(0, texture, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
  copy(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, size);
  glFinish();
  CHECK(api->EndFrameCapture(parent, NULL));
  CHECK(SetEvent(done));
  worker.join();
  CloseHandle(ready);
  CloseHandle(done);
  CHECK(!leaked);
  CHECK(wglGetCurrentContext() == parent && wglGetCurrentDC() == dc);
  std::vector<unsigned char> output(size);
  read(GL_COPY_WRITE_BUFFER, 0, size, output.data());
  CHECK(output == pixels);
  CHECK(wglMakeCurrent(NULL, NULL) && wglDeleteContext(parent));
  CHECK(!wglGetCurrentContext());
  for(HDC h : {dc, other})
  {
    HWND window = WindowFromDC(h);
    ReleaseDC(window, h);
    DestroyWindow(window);
  }
  return 0;
}
