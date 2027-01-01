#include "sysroot.h"
#include <cassert>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <rumur/rumur.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#ifdef __FreeBSD__
#include <sys/sysctl.h>
#include <sys/types.h>
#endif

/// `readlink`-alike that dynamically allocates
static char *readln(const char *path) {
  assert(path != nullptr);

  struct stat st;
  if (lstat(path, &st) < 0)
    return nullptr;

  // quoting Linux’s `readlink` man page, “Some magic symlinks under (for
  // example) /proc and /sys report 'st_size' as zero. In that case, take
  // PATH_MAX as a "good enough" estimate.”
  const size_t size = st.st_size == 0 ? PATH_MAX : ((size_t)st.st_size + 1);

  char *const out = reinterpret_cast<char *>(malloc(size));
  if (out == nullptr)
    return nullptr;

  const ssize_t written = readlink(path, out, size);
  if (written < 0) {
    free(out);
    return nullptr;
  }

  // if the write was truncated and we had a realistic estimate of the required
  // bytes, we lost a race with someone changing the target
  if ((size_t)written == size && st.st_size > 0) {
    free(out);
    return nullptr;
  }

  // success
  out[written] = '\0';
  return out;
}

/// find a path to ourselves
static char *find_me(void) {

  // Linux
  char *path = readln("/proc/self/exe");
  if (path != nullptr)
    return path;

  // DragonFly BSD, FreeBSD
  path = readln("/proc/curproc/file");
  if (path != nullptr)
    return path;

  // NetBSD
  path = readln("/proc/curproc/exe");
  if (path != nullptr)
    return path;

// /proc-less FreeBSD
#ifdef __FreeBSD__
  {
    int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
    static const size_t MIB_LENGTH = sizeof(mib) / sizeof(mib[0]);

    do {
      // determine how long the path is
      size_t buf_size = 0;
      if (sysctl(mib, MIB_LENGTH, nullptr, &buf_size, nullptr, 0) < 0)
        break;
      assert(buf_size > 0);

      // make enough space for the target path
      char *buf = reinterpret_cast<char *>(malloc(buf_size));
      if (buf == nullptr)
        break;

      // resolve it
      if (sysctl(mib, MIB_LENGTH, buf, &buf_size, nullptr, 0) == 0)
        return buf;
      free(buf);
    } while (0);
  }
#endif

  // macOS
#ifdef __APPLE__
  {
    // determine how many bytes we will need to allocate
    uint32_t buf_size = 0;
    const int rc __attribute__((unused)) =
        _NSGetExecutablePath(nullptr, &buf_size);
    assert(rc != 0);
    assert(buf_size > 0);

    path = reinterpret_cast<char *>(malloc(buf_size));
    if (path == nullptr)
      return nullptr;

    // retrieve the actual path
    if (_NSGetExecutablePath(path, &buf_size) < 0) {
      free(path);
      return nullptr;
    }

    // try to resolve any levels of symlinks if possible
    while (true) {
      char *const buf = readln(path);
      if (buf == nullptr)
        return path;

      free(path);
      path = buf;
    }
  }
#endif

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunreachable-code-return"
#endif
  return nullptr;
#ifdef __clang__
#pragma clang diagnostic pop
#endif
}

/// is the given path a symlink?
///
/// @param path Path to check
/// @return 1 for “is a symlink”, 0 for “is not a symlink”, otherwise a negative
///   errno value
static int is_symlink(const char *path) {

  struct stat st;
  if (lstat(path, &st) < 0)
    return -errno;

  return S_ISLNK(st.st_mode) != 0;
}

/// recursively resolve symlinks
///
/// This function consumes its input, `path`. Callers should not attempt to
/// `free` or otherwise use `path` after calling this function.
///
/// @param path Path to resolve
/// @return Heap-allocated resolved path on success
static char *resolve(char *path) {
  assert(path != nullptr);

  while (true) {
    const int r = is_symlink(path);
    if (r < 0) {
      std::cerr << "failed to read attributes of " << path << ": "
                << strerror(-r) << '\n';
      free(path);
      return nullptr;
    }
    if (r == 0)
      break;
    char *const resolved = readln(path);
    if (resolved == nullptr) {
      std::cerr << "failed to read target of symlink " << path << '\n';
      free(path);
      return nullptr;
    }
    free(path);
    path = resolved;
  }
  return path;
}

/// locate the path we were installed into
///
/// For example, if Rumur is at /foo/bar/bin/rumur, this function finds
/// /foo/bar.
///
/// @return Install prefix or null on failure
static char *get_install_prefix() {

  // find a canonical path to myself
  char *const a_me = find_me();
  if (a_me == nullptr) {
    std::cerr << "failed to find the path of the rumur executable\n";
    return nullptr;
  }
  char *const me = resolve(a_me);
  if (me == nullptr)
    return nullptr;

  // truncate this to the install prefix
  const size_t me_len = strlen(me);
  const char SUFFIX[] = "/bin/rumur";
  const size_t SUFFIX_LEN = strlen(SUFFIX);
  if (me_len < SUFFIX_LEN || strcmp(me + me_len - SUFFIX_LEN, SUFFIX) != 0) {
    std::cerr << "resolved path " << me << " does not end in " << SUFFIX
              << '\n';
    free(me);
    return nullptr;
  }
  me[me_len - SUFFIX_LEN] = '\0';

  return me;
}

int print_cxxflags(std::ostream &out) {

  char *const root = get_install_prefix();
  if (root == nullptr)
    return -1;

  out << "-I" << root << "/include\n";
  free(root);
  return 0;
}

/// possible library directories in order of preference
static const char *LIB[] = {"lib", "lib64", "lib32"};

int print_file_name(std::ostream &out, const char *filename) {
  assert(filename != nullptr);

  char *const r = get_install_prefix();
  if (r == nullptr)
    return -1;
  const std::string root{r};
  free(r);

  // files we support finding, in priority order
  const char *NAME[] = {"librumur.a", "librumur.so", "librumur.dylib"};

  for (const char *name : NAME) {
    if (strcmp(name, filename) != 0)
      continue;
    for (const char *l : LIB) {
      const std::string lib = root + "/" + l + "/" + filename;
      if (access(lib.c_str(), F_OK) == 0) {
        out << lib << '\n';
        return 0;
      }
    }
    std::cerr << "failed to find " << filename << '\n';
    return -1;
  }

  // treat “librumur” as an alias for anything in `NAME`
  if (strcmp(filename, "librumur") == 0) {
    for (const char *l : LIB) {
      for (const char *name : NAME) {
        const std::string lib = root + "/" + l + "/" + name;
        if (access(lib.c_str(), F_OK) == 0) {
          out << lib << '\n';
          return 0;
        }
      }
    }
    std::cerr << "failed to find " << filename << '\n';
    return -1;
  }

  std::cerr << "unsupported file name: " << filename << '\n';
  return -1;
}

int print_install_prefix(std::ostream &out) {
  char *const root = get_install_prefix();
  if (root == nullptr)
    return -1;

  out << root << '\n';
  free(root);

  return 0;
}

int print_ldflags(std::ostream &out) {

  char *const r = get_install_prefix();
  if (r == nullptr)
    return -1;
  const std::string root{r};
  free(r);

  // figure out which library directory was installed into
  const char *lib = nullptr;
  for (const char *l : LIB) {
    const std::string liba = root + "/" + l + "/librumur.a";
    if (access(liba.c_str(), F_OK) == 0) {
      lib = l;
      break;
    }
    const std::string libso = root + "/" + l + "/librumur.so";
    if (access(libso.c_str(), F_OK) == 0) {
      lib = l;
      break;
    }
    const std::string libdy = root + "/" + l + "/librumur.dylib";
    if (access(libdy.c_str(), F_OK) == 0) {
      lib = l;
      break;
    }
  }
  if (lib == nullptr) {
    std::cerr << "failed to find library directory\n";
    return -1;
  }

  out << "-L" << root << '/' << lib << " -lrumur\n";
  return 0;
}

int print_rc(std::ostream &out) {

  char *const r = get_install_prefix();
  if (r == nullptr)
    return -1;
  const std::string root{r};
  free(r);

  // figure out which library directory was installed into
  const char *lib = nullptr;
  for (const char *l : LIB) {
    const std::string liba = root + "/" + l + "/librumur.a";
    if (access(liba.c_str(), F_OK) == 0) {
      lib = l;
      break;
    }
    const std::string libso = root + "/" + l + "/librumur.so";
    if (access(libso.c_str(), F_OK) == 0) {
      lib = l;
      break;
    }
    const std::string libdy = root + "/" + l + "/librumur.dylib";
    if (access(libdy.c_str(), F_OK) == 0) {
      lib = l;
      break;
    }
  }
  if (lib == nullptr) {
    std::cerr << "failed to find library directory\n";
    return -1;
  }

  out << "#/bin/sh\n"
      << '\n'
      << "# Rumur " << rumur_get_version() << " setup script\n"
      << "#\n"
      << "# Source this to configure Rumur in your current shell. This script\n"
      << "# is intended to work in Bash, Csh, Dash, Tcsh, or Zsh.\n"
      << "\n"
      << "# The idiom `unsetenv 2>/dev/null` is used for “is this csh/tcsh?”\n"
      << "# This works because shells parse this differently:\n"
      << "#\n"
      << "#   csh/tcsh: command ─┐         ┌─ stdout redirection\n"
      << "#                 ┌────┴───┐┌────┴───┐\n"
      << "#                 unsetenv 2>/dev/null\n"
      << "#                 └────┬─┘ └─────┬───┘\n"
      << "#   others:   command ─┘         └─ stderr redirection\n"
      << "#\n"
      << "# Unsetting $2 does nothing because this is not a legal csh/tcsh\n"
      << "# variable name. And redirecting stderr hides the command-not-found\n"
      << "# error on other shells.\n"
      << "#\n"
      << "# After this some gymnastics are required to set environment\n"
      << "# variables on both csh/tcsh and bash/dash/zsh without triggering\n"
      << "# confusing warnings and error messages. The main complication is\n"
      << "# that csh/tcsh parses full lines and examines all variables even\n"
      << "# in dead branches, so all referenced variables need to be defined.\n"
      << "# The basic pattern we use is:\n"
      << "#\n"
      << "#   unsetenv 2>/dev/null && test ${?FOO} -eq 0 && \\\n"
      << "#     setenv FLAG 1 || true\n"
      << "#   unsetenv 2>/dev/null && test ${?FLAG} -eq 1 && \\\n"
      << "#     setenv FOO \"bar\" || true\n"
      << "#   unsetenv 2>/dev/null && test ${?FLAG} -eq 0 && \\\n"
      << "#     setenv FOO \"bar:${FOO}\" || true\n"
      << "#   unsetenv 2>/dev/null && unsetenv FLAG || true\n"
      << "#   unsetenv 2>/dev/null || test \"${FOO}\" != \"\" && \\\n"
      << "#     export FOO=\"bar:${FOO}\" || true\n"
      << "#   unsetenv 2>/dev/null || test \"${FOO}\" = \"\" && \\\n"
      << "#     export FOO=\"bar\" || true\n";

  const char is_csh[] = "unsetenv 2>/dev/null";

  out << '\n'
      << "# make Rumur tools runnable\n"
      << is_csh << " && setenv PATH \"" << root
      << "/bin:${PATH}\" || export PATH=\"" << root << "/bin:${PATH}\"\n";

  out << '\n'
      << "# teach C++ compilers to find librumur’s headers\n"
      << is_csh << " && test ${?CPLUS_INCLUDE_PATH} -eq 0 && \\\n"
      << "  setenv __UD 1 || true\n"
      << is_csh << " && test ${?__UD} -eq 1 && \\\n"
      << "  setenv CPLUS_INCLUDE_PATH \"" << root << "/include\" || true\n"
      << is_csh << " && test ${?__UD} -eq 0 && \\\n"
      << "  setenv CPLUS_INCLUDE_PATH \"" << root
      << "/include:${CPLUS_INCLUDE_PATH}\" || true\n"
      << is_csh << " && unsetenv __UD || true\n"
      << is_csh << " || test \"${CPLUS_INCLUDE_PATH}\" != \"\" && \\\n"
      << "  export CPLUS_INCLUDE_PATH=\"" << root
      << "/include:${CPLUS_INCLUDE_PATH}\" || true\n"
      << is_csh << " || test \"${CPLUS_INCLUDE_PATH}\" = \"\" && \\\n"
      << "  export CPLUS_INCLUDE_PATH=\"" << root << "/include\" || true\n";

  out << '\n'
      << "# teach static linkers to find librumur\n"
      << is_csh << " && test ${?LIBRARY_PATH} -eq 0 && \\\n"
      << "  setenv __UD 1 || true\n"
      << is_csh << " && test ${?__UD} -eq 1 && \\\n"
      << "  setenv LIBRARY_PATH \"" << root << '/' << lib << "\" || true\n"
      << is_csh << " && test ${?__UD} -eq 0 && \\\n"
      << "  setenv LIBRARY_PATH \"" << root << '/' << lib
      << ":${LIBRARY_PATH}\" || true\n"
      << is_csh << " && unsetenv __UD || true\n"
      << is_csh << " || test \"${LIBRARY_PATH}\" != \"\" && \\\n"
      << "  export LIBRARY_PATH=\"" << root << '/' << lib
      << ":${LIBRARY_PATH}\" || true\n"
      << is_csh << " || test \"${LIBRARY_PATH}\" = \"\" && \\\n"
      << "  export LIBRARY_PATH=\"" << root << '/' << lib << "\" || true\n";

  out << '\n'
      << "# teach dynamic linkers to find librumur\n"
      << is_csh << " && test ${?DYLD_LIBRARY_PATH} -eq 0 && \\\n"
      << "  setenv __UD 1 || true\n"
      << is_csh << " && test ${?__UD} -eq 1 && \\\n"
      << "  setenv DYLD_LIBRARY_PATH \"" << root << '/' << lib << "\" || true\n"
      << is_csh << " && test ${?__UD} -eq 0 && \\\n"
      << "  setenv DYLD_LIBRARY_PATH \"" << root << '/' << lib
      << ":${DYLD_LIBRARY_PATH}\" || true\n"
      << is_csh
      << " || test \"`uname`\" = \"Darwin\" -a "
         "\"${DYLD_LIBRARY_PATH}\" != \"\" && \\\n"
      << "  export DYLD_LIBRARY_PATH=\"" << root << '/' << lib
      << ":${DYLD_LIBRARY_PATH}\" || true\n"
      << is_csh
      << " || test \"`uname`\" = \"Darwin\" -a "
         "\"${DYLD_LIBRARY_PATH}\" = \"\" && \\\n"
      << "  export DYLD_LIBRARY_PATH=\"" << root << '/' << lib << "\" || true\n"
      << is_csh
      << " && test ${?__UD} -eq 1 && unset "
         "DYLD_LIBRARY_PATH || true\n"
      << is_csh << " && unsetenv __UD || true\n"
      << is_csh << " && test ${?LD_LIBRARY_PATH} -eq 0 && \\\n"
      << "  setenv __UD 1 || true\n"
      << is_csh << " && test ${?__UD} -eq 1 && \\\n"
      << "  setenv LD_LIBRARY_PATH \"" << root << '/' << lib << "\" || true\n"
      << is_csh << " && test ${?__UD} -eq 0 && \\\n"
      << "  setenv LD_LIBRARY_PATH \"" << root << '/' << lib
      << ":${LD_LIBRARY_PATH}\" || true\n"
      << is_csh
      << " || test \"`uname`\" != \"Darwin\" -a "
         "\"${LD_LIBRARY_PATH}\" != \"\" && \\\n"
      << "  export LD_LIBRARY_PATH=\"" << root << '/' << lib
      << ":${LD_LIBRARY_PATH}\" || true\n"
      << is_csh
      << " || test \"`uname`\" != \"Darwin\" -a "
         "\"${LD_LIBRARY_PATH}\" = \"\" && \\\n"
      << "  export LD_LIBRARY_PATH=\"" << root << '/' << lib << "\" || true\n"
      << is_csh
      << " && test ${?__UD} -eq 1 && unset "
         "LD_LIBRARY_PATH || true\n"
      << is_csh << " && unsetenv __UD || true\n";

  out << '\n'
      << "# teach CMake to find librumurConfig.cmake\n"
      << is_csh << " && setenv rumur_ROOT \"" << root
      << "\" || export rumur_ROOT=\"" << root << "\"\n";

  return 0;
}
