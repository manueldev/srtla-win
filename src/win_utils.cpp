#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#include <vector>
#include <cstdlib>
#include <ctime>

#pragma comment(lib, "advapi32.lib")

// fcntl replacement for Windows
int fcntl_win(int fd, int cmd, int flags) {
    u_long mode = (flags & 1) ? 1 : 0;  // O_NONBLOCK flag
    if (cmd == 2) {  // F_SETFL
        return ioctlsocket(fd, FIONBIO, &mode);
    }
    return 0;  // F_GETFL - just return 0
}

// Socket creation with non-blocking support
int socket_nonblock_win(int family, int type, int protocol) {
    int fd = socket(family, type, protocol);
    if (fd != -1) {
        u_long mode = 1;
        ioctlsocket(fd, FIONBIO, &mode);
    }
    return fd;
}

// Windows random bytes implementation
std::vector<char> get_random_bytes_win(size_t size) {
    std::vector<char> ret(size);
    HCRYPTPROV hProv;
    
    if (CryptAcquireContext(&hProv, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        CryptGenRandom(hProv, (DWORD)size, (BYTE*)ret.data());
        CryptReleaseContext(hProv, 0);
    } else {
        // Fallback to less secure method
        srand((unsigned int)time(NULL));
        for (size_t i = 0; i < size; i++) {
            ret[i] = (char)(rand() % 256);
        }
    }
    
    return ret;
}

#endif // _WIN32