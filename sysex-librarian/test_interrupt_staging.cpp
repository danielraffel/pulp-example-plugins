#include <csignal>
#include <cstdio>

#include <fcntl.h>

namespace {

int interrupt_after_staging(std::FILE* stream) {
    const auto flags = ::fcntl(::fileno(stream), F_GETFL);
    const bool staging = flags >= 0 && (flags & O_ACCMODE) == O_WRONLY;
    const auto result = std::fclose(stream);
    if (staging)
        std::raise(SIGINT);
    return result;
}

__attribute__((used, section("__DATA,__interpose")))
const struct {
    int (*replacement)(std::FILE*);
    int (*original)(std::FILE*);
} close_interpose{interrupt_after_staging, std::fclose};

} // namespace
