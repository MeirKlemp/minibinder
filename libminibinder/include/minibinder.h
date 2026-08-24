#ifndef MINIBINDER_H_
#define MINIBINDER_H_

#ifdef __cplusplus
extern "C" {
#endif

#define MINIB_API __attribute__((visibility("default")))

MINIB_API int minib_ping(unsigned long in, unsigned long *out);

#ifdef __cplusplus
}
#endif

#endif
