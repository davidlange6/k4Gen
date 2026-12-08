#ifndef GENERATION_PIPEREADERHELPER_H
#define GENERATION_PIPEREADERHELPER_H

#include "HepMC3/Reader.h"
#include "HepMC3/ReaderAscii.h"
#include "HepMC3/ReaderAsciiHepMC2.h"
#include "HepMC3/ReaderLHEF.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <istream>
#include <memory>
#include <streambuf>
#include <string>
#include <vector>

namespace k4Gen {

/// Input stream over a file descriptor that first returns a given head (the bytes already read
/// to detect the format) and then reads from the descriptor. Reads return whatever is available,
/// so events arriving through a pipe are seen at once. Closes the descriptor when destroyed.
class FdInputStream : public std::istream {
public:
  FdInputStream(int fd, std::string head) : std::istream(nullptr), m_buf(fd, std::move(head)) { rdbuf(&m_buf); }

private:
  class Buf : public std::streambuf {
  public:
    Buf(int fd, std::string head) : m_fd(fd), m_head(std::move(head)), m_buffer(64 * 1024) {
      if (!m_head.empty()) {
        setg(m_head.data(), m_head.data(), m_head.data() + m_head.size());
      }
    }
    ~Buf() override { ::close(m_fd); }
    Buf(const Buf&) = delete;
    Buf& operator=(const Buf&) = delete;

  protected:
    int_type underflow() override {
      if (gptr() < egptr()) {
        return traits_type::to_int_type(*gptr());
      }
      ssize_t n;
      do {
        n = ::read(m_fd, m_buffer.data(), m_buffer.size());
      } while (n < 0 && errno == EINTR);
      if (n <= 0) {
        return traits_type::eof();
      }
      setg(m_buffer.data(), m_buffer.data(), m_buffer.data() + n);
      return traits_type::to_int_type(*gptr());
    }

  private:
    int m_fd;
    std::string m_head;
    std::vector<char> m_buffer;
  };

  Buf m_buf;
};

/// Open a named pipe once and return a HepMC3 reader for its content. HepMC3::deduce_reader
/// cannot be used on a pipe: it reads the first lines to detect the format and then rewinds or
/// reopens, which loses data unless the writer happened to write it all in one go.
/// Blocks until a writer opens the pipe and has written the header. Returns nullptr if the
/// format is not recognised (HepMC3 ascii, HepMC2 ascii or LHEF) or the pipe is empty.
inline std::shared_ptr<HepMC3::Reader> openPipeReader(const std::string& path) {
  int fd;
  do {
    fd = open(path.c_str(), O_RDONLY);
  } while (fd < 0 && errno == EINTR);
  if (fd < 0) {
    return nullptr;
  }

  // Read until a format marker shows up; the header is at most a few short lines
  enum class Format { Unknown, HepMC3, HepMC2, LHEF } format = Format::Unknown;
  std::string head;
  char chunk[4096];
  while (format == Format::Unknown && head.size() < 64 * 1024) {
    ssize_t n = read(fd, chunk, sizeof(chunk));
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      break;
    }
    head.append(chunk, n);
    // Only look at complete lines, a marker might be split between two reads
    const std::string complete = head.substr(0, head.rfind('\n') + 1);
    if (complete.find("HepMC::Asciiv3") != std::string::npos) {
      format = Format::HepMC3;
    } else if (complete.find("HepMC::IO_GenEvent") != std::string::npos) {
      format = Format::HepMC2;
    } else if (complete.find("<LesHouchesEvents") != std::string::npos) {
      format = Format::LHEF;
    } else if (std::count(complete.begin(), complete.end(), '\n') >= 10) {
      break;
    }
  }
  if (format == Format::Unknown) {
    close(fd);
    return nullptr;
  }

  auto stream = std::make_shared<FdInputStream>(fd, std::move(head));
  switch (format) {
  case Format::HepMC3:
    return std::make_shared<HepMC3::ReaderAscii>(stream);
  case Format::HepMC2:
    return std::make_shared<HepMC3::ReaderAsciiHepMC2>(stream);
  case Format::LHEF:
    return std::make_shared<HepMC3::ReaderLHEF>(stream);
  default:
    return nullptr;
  }
}

} // namespace k4Gen

#endif // GENERATION_PIPEREADERHELPER_H
