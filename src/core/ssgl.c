#include "ssgl.h"

#ifdef _WIN32

#define X(type, name) type name;
SSGL_FUNCS(X)
#undef X

static PROC load_one(HMODULE lib, const char *name) {
  PROC p = wglGetProcAddress(name);
  /* Some drivers return small sentinel values instead of NULL. */
  if (p == 0 || p == (PROC)1 || p == (PROC)2 || p == (PROC)3 || p == (PROC)-1)
    p = GetProcAddress(lib, name);
  return p;
}

int ssgl_load(void) {
  HMODULE lib = GetModuleHandleA("opengl32.dll");
  int ok = 1;
#define X(type, name) name = (type)(void (*)(void))load_one(lib, #name); if (!name) ok = 0;
  SSGL_FUNCS(X)
#undef X
  return ok;
}

#endif
