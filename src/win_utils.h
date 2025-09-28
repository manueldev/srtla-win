#ifndef WIN_UTILS_H
#define WIN_UTILS_H

#ifdef _WIN32
#include <vector>
#include <cstddef>

// Windows-specific C++ functions
std::vector<char> get_random_bytes_win(size_t size);

// Windows socket utilities
int fcntl_win(int fd, int cmd, int flags);
int socket_nonblock_win(int family, int type, int protocol);

#endif // _WIN32

#endif // WIN_UTILS_H