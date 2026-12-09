#ifndef SK_THREAD_H
#define SK_THREAD_H

#if defined(__EMSCRIPTEN__)
static inline void sk_thread_set_name(const char *name) {
  (void)name;
}
#elif defined(__linux__)
#include <string.h>
#include <sys/prctl.h>
static inline void sk_thread_set_name(const char *name) {
  if (!name) return;
  char buf[16];
  size_t i = 0;
  for (; i < 15 && name[i] != '\0'; i++) {
    buf[i] = name[i];
  }
  buf[i] = '\0';
  prctl(PR_SET_NAME, (unsigned long)buf, 0, 0, 0);
}
#elif defined(__APPLE__)
#include <pthread.h>
static inline void sk_thread_set_name(const char *name) {
  if (name) pthread_setname_np(name);
}
#elif defined(_WIN32)
static inline void sk_thread_set_name(const char *name) {
  (void)name;
}
#else
static inline void sk_thread_set_name(const char *name) {
  (void)name;
}
#endif

#endif /* SK_THREAD_H */
