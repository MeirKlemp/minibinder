#ifndef LIBMINIBINDER_EXPORT_H_
#define LIBMINIBINDER_EXPORT_H_

#if defined(__GNUC__) || defined(__clang__)
#define MINIB_API   __attribute__((visibility("default")))
#define MINIB_LOCAL __attribute__((visibility("hidden")))
#else
#define MINIB_API
#define MINIB_LOCAL
#endif

#endif
