#include "atomic_file.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace aegis {

void writeFileAtomically(const std::string &path, const std::string &contents) {
  std::string templatePath = path + ".tmp.XXXXXX";
  std::vector<char> mutableTemplate(templatePath.begin(), templatePath.end());
  mutableTemplate.push_back('\0');

  const int descriptor = mkstemp(mutableTemplate.data());
  if (descriptor < 0)
    throw std::system_error(errno, std::generic_category(),
                            "Unable to create temporary file for " + path);
  const std::string temporaryPath(mutableTemplate.data());
  int openDescriptor = descriptor;

  try {
    size_t written = 0;
    while (written < contents.size()) {
      const ssize_t count =
          write(openDescriptor, contents.data() + written, contents.size() - written);
      if (count < 0 && errno == EINTR)
        continue;
      if (count <= 0)
        throw std::system_error(count == 0 ? EIO : errno,
                                std::generic_category(),
                                "Unable to write temporary file for " + path);
      written += static_cast<size_t>(count);
    }

    if (fsync(openDescriptor) < 0)
      throw std::system_error(errno, std::generic_category(),
                              "Unable to flush temporary file for " + path);
    if (close(openDescriptor) < 0) {
      const int error = errno;
      openDescriptor = -1;
      throw std::system_error(error, std::generic_category(),
                              "Unable to close temporary file for " + path);
    }
    openDescriptor = -1;

    if (rename(temporaryPath.c_str(), path.c_str()) < 0)
      throw std::system_error(errno, std::generic_category(),
                              "Unable to replace " + path);
  } catch (...) {
    if (openDescriptor >= 0)
      close(openDescriptor);
    unlink(temporaryPath.c_str());
    throw;
  }
}

} // namespace aegis
