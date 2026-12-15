#pragma once

#include <cerrno>
#include <cstdint>

namespace simeng {
namespace OS {

/** Linux error numbers, as returned (negated) by syscalls to the simulated
 * program. Use these rather than the host's <cerrno> values, which differ on
 * macOS (e.g. EAGAIN is 35 on macOS, 11 on Linux). Prefixed because the
 * unprefixed names are macros in <errno.h>. */
namespace linux_errno {
static constexpr int64_t LINUX_EPERM = 1;
static constexpr int64_t LINUX_ENOENT = 2;
static constexpr int64_t LINUX_ESRCH = 3;
static constexpr int64_t LINUX_EIO = 5;
static constexpr int64_t LINUX_EBADF = 9;
static constexpr int64_t LINUX_EAGAIN = 11;
static constexpr int64_t LINUX_ENOMEM = 12;
static constexpr int64_t LINUX_EFAULT = 14;
static constexpr int64_t LINUX_EEXIST = 17;
static constexpr int64_t LINUX_ENODEV = 19;
static constexpr int64_t LINUX_EINVAL = 22;
static constexpr int64_t LINUX_EMFILE = 24;
static constexpr int64_t LINUX_ENOTTY = 25;
static constexpr int64_t LINUX_ERANGE = 34;
static constexpr int64_t LINUX_EDEADLK = 35;
static constexpr int64_t LINUX_ENAMETOOLONG = 36;
static constexpr int64_t LINUX_ENOLCK = 37;
static constexpr int64_t LINUX_ENOSYS = 38;
static constexpr int64_t LINUX_ENOTEMPTY = 39;
static constexpr int64_t LINUX_ELOOP = 40;
static constexpr int64_t LINUX_EOVERFLOW = 75;
static constexpr int64_t LINUX_EILSEQ = 84;
static constexpr int64_t LINUX_EOPNOTSUPP = 95;
static constexpr int64_t LINUX_ETIMEDOUT = 110;
static constexpr int64_t LINUX_ECANCELED = 125;
}  // namespace linux_errno

/** Translate a host errno value to the Linux value. */
inline int64_t hostToLinuxErrno(int hostErrno) {
#ifdef __linux__
  return hostErrno;
#else
  using namespace linux_errno;
  // macOS and Linux agree on 1-34, except 11 (EDEADLK on macOS, EAGAIN on
  // Linux)
  if (hostErrno >= 1 && hostErrno <= 34 && hostErrno != EDEADLK)
    return hostErrno;
  switch (hostErrno) {
    case EDEADLK:
      return LINUX_EDEADLK;
    case EAGAIN:
      return LINUX_EAGAIN;
    case ENAMETOOLONG:
      return LINUX_ENAMETOOLONG;
    case ENOLCK:
      return LINUX_ENOLCK;
    case ENOSYS:
      return LINUX_ENOSYS;
    case ENOTEMPTY:
      return LINUX_ENOTEMPTY;
    case ELOOP:
      return LINUX_ELOOP;
    case EOVERFLOW:
      return LINUX_EOVERFLOW;
    case EILSEQ:
      return LINUX_EILSEQ;
    case ENOTSUP:
    case EOPNOTSUPP:
      return LINUX_EOPNOTSUPP;
    case ETIMEDOUT:
      return LINUX_ETIMEDOUT;
    case ECANCELED:
      return LINUX_ECANCELED;
    default:
      return LINUX_EIO;
  }
#endif
}

/** Convert the result of a host call that returns -1 and sets errno into a
 * syscall result: the value itself on success, -<Linux errno> on failure.
 * Must wrap the host call directly, before anything else can change errno. */
inline int64_t hostResult(int64_t result) {
  return result < 0 ? -hostToLinuxErrno(errno) : result;
}

}  // namespace OS
}  // namespace simeng
