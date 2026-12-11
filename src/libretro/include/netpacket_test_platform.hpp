#pragma once

// OS primitives for the two-process Netpacket test harness.
// The protocol, artificial latency, and assertions stay in the test.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <string>

namespace netpacket_test_platform {
using Socket = SOCKET;
using Process = HANDLE;
using PollDescriptor = WSAPOLLFD;
constexpr Socket invalidSocket = INVALID_SOCKET;

inline bool initialize() {
    WSADATA data{};
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
}
inline void closeSocket(Socket socket) { ::closesocket(socket); }
inline sockaddr_in loopback(unsigned port = 0) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(static_cast<u_short>(port));
    return address;
}
inline bool bindSocket(Socket socket, unsigned port = 0) {
    auto address = loopback(port);
    return ::bind(socket, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0;
}
inline unsigned localPort(Socket socket) {
    sockaddr_in address{};
    int size = sizeof(address);
    if (::getsockname(socket, reinterpret_cast<sockaddr *>(&address), &size) != 0)
        return 0;
    return ntohs(address.sin_port);
}
inline Socket makeSocket() {
    return ::WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
}
inline int makeDatagramPair(Socket (&pair)[2]) {
    pair[0] = makeSocket();
    pair[1] = makeSocket();
    if (pair[0] != invalidSocket && pair[1] != invalidSocket &&
        bindSocket(pair[0]) && bindSocket(pair[1]))
        return 0;
    for (const auto socket : pair)
        if (socket != invalidSocket)
            closeSocket(socket);
    return -1;
}
inline bool configureSocket(Socket socket) {
    u_long enabled = 1;
    return ::ioctlsocket(socket, FIONBIO, &enabled) == 0;
}
inline bool connectSocket(Socket socket, unsigned port) {
    auto address = loopback(port);
    return ::connect(socket, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0;
}
inline Socket openChildSocket(unsigned local, unsigned peer) {
    const Socket socket = makeSocket();
    if (socket == invalidSocket)
        return socket;
    if (bindSocket(socket, local) && connectSocket(socket, peer) && configureSocket(socket))
        return socket;
    closeSocket(socket);
    return invalidSocket;
}
inline int sendPacket(Socket socket, const void *data, std::size_t size) {
    return ::send(socket, static_cast<const char *>(data), static_cast<int>(size), 0);
}
inline int receivePacket(Socket socket, void *data, std::size_t size, bool = false) {
    const int result = ::recv(socket, static_cast<char *>(data), static_cast<int>(size), 0);
    if (result == SOCKET_ERROR) {
        switch (WSAGetLastError()) {
        case WSAEINTR: errno = EINTR; break;
        case WSAEWOULDBLOCK: errno = EAGAIN; break;
        case WSAECONNRESET: errno = ECONNREFUSED; break;
        default: errno = EIO; break;
        }
    }
    return result;
}
inline PollDescriptor observe(Socket socket) { return {socket, POLLRDNORM, 0}; }
inline int waitReadable(PollDescriptor (&descriptors)[2], int durationMs) {
    PollDescriptor active[2]{};
    unsigned indices[2]{}, count = 0;
    for (unsigned i = 0; i < 2; ++i) {
        if (descriptors[i].fd != invalidSocket) {
            indices[count] = i;
            active[count++] = descriptors[i];
        }
    }
    if (count == 0) {
        ::Sleep(static_cast<DWORD>(durationMs));
        return 0;
    }
    const int result = ::WSAPoll(active, count, durationMs);
    if (result == SOCKET_ERROR)
        errno = EIO;
    for (unsigned i = 0; i < count; ++i)
        descriptors[indices[i]].revents = active[i].revents;
    return result;
}
inline bool ready(const PollDescriptor &descriptor) {
    return (descriptor.revents & (POLLRDNORM | POLLHUP | POLLERR)) != 0;
}
inline Process startChild(const std::wstring &arguments) {
    wchar_t executable[32768]{};
    const DWORD size = ::GetModuleFileNameW(nullptr, executable, 32768);
    if (!size || size >= 32768)
        return nullptr;
    std::wstring command = L"\"" + std::wstring(executable, size) + L"\" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    if (!::CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE,
                          0, nullptr, nullptr, &startup, &info))
        return nullptr;
    ::CloseHandle(info.hThread);
    return info.hProcess;
}
inline int reapChild(Process child, int *status, bool nonblocking = false) {
    const DWORD wait = ::WaitForSingleObject(child, nonblocking ? 0 : INFINITE);
    if (wait == WAIT_TIMEOUT)
        return 0;
    DWORD code = 1;
    if (wait != WAIT_OBJECT_0 || !::GetExitCodeProcess(child, &code)) {
        errno = EIO;
        return -1;
    }
    *status = code == 0 ? 0 : 1;
    return 1;
}
inline void releaseChild(Process child) { ::CloseHandle(child); }
inline void terminateChild(Process child) { ::TerminateProcess(child, 1); }
inline bool exitedSuccessfully(int status) { return status == 0; }
[[noreturn]] inline void exitChild(int status) { std::exit(status); }
}
#else
#include <cerrno>
#include <cstddef>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace netpacket_test_platform {
using Socket = int;
using Process = pid_t;
using PollDescriptor = pollfd;
constexpr Socket invalidSocket = -1;

inline int makeDatagramPair(Socket (&pair)[2]) {
    return ::socketpair(AF_UNIX, SOCK_DGRAM, 0, pair);
}

inline bool configureSocket(Socket socket) {
#ifdef SO_NOSIGPIPE
    const int enabled = 1;
    return ::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled,
                        sizeof(enabled)) == 0;
#else
    (void)socket;
    return true;
#endif
}

inline auto sendPacket(Socket socket, const void *data, std::size_t size) {
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    return ::send(socket, data, size, flags);
}

inline auto receivePacket(Socket socket, void *data, std::size_t size,
                          bool nonblocking = false) {
    return ::recv(socket, data, size, nonblocking ? MSG_DONTWAIT : 0);
}

inline PollDescriptor observe(Socket socket) {
    return {socket, POLLIN, 0};
}

inline int waitReadable(PollDescriptor (&descriptors)[2], int durationMs) {
    return ::poll(descriptors, 2, durationMs);
}

inline bool ready(const PollDescriptor &descriptor) {
    return (descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0;
}

inline void closeSocket(Socket socket) { ::close(socket); }
inline Process startChild() { return ::fork(); }
inline int reapChild(Process child, int *status, bool nonblocking = false) {
    const auto result = ::waitpid(child, status, nonblocking ? WNOHANG : 0);
    return result == child ? 1 : static_cast<int>(result);
}
inline void releaseChild(Process) {}
inline void terminateChild(Process child) { ::kill(child, SIGTERM); }
inline bool exitedSuccessfully(int status) {
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
[[noreturn]] inline void exitChild(int status) { ::_exit(status); }
}
#endif
