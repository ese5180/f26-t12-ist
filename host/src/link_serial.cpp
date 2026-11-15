// USB serial link (Windows COM ports, or POSIX ttys) and port listing.
#include <atomic>
#include <format>
#include <thread>

#include "link.hpp"
#include "util.hpp"

#ifdef _WIN32
#include <windows.h>
// windows.h first
#include <devguid.h>
#include <setupapi.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

#include <climits>
#include <cstdlib>
#endif

namespace ist {

#ifdef _WIN32

struct SerialLink::Impl {
    HANDLE h = INVALID_HANDLE_VALUE;
    std::atomic<bool> stop{false};
    std::thread reader;
};

SerialLink::SerialLink(const std::string& port, int baud) : Link("USB"), impl_(std::make_unique<Impl>()) {
    std::string path = starts_with(port, "\\\\.\\") ? port : "\\\\.\\" + port;
    impl_->h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (impl_->h == INVALID_HANDLE_VALUE)
        throw LinkError(std::format("could not open {} (error {})", port, GetLastError()));
    DCB dcb{};
    dcb.DCBlength = sizeof dcb;
    GetCommState(impl_->h, &dcb);
    dcb.BaudRate = static_cast<DWORD>(baud);
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    if (!SetCommState(impl_->h, &dcb)) {
        CloseHandle(impl_->h);
        throw LinkError(std::format("could not configure {} (error {})", port, GetLastError()));
    }
    // A read returns as soon as a byte is there, or after 50 ms.
    COMMTIMEOUTS to{};
    to.ReadIntervalTimeout = MAXDWORD;
    to.ReadTotalTimeoutMultiplier = MAXDWORD;
    to.ReadTotalTimeoutConstant = 50;
    to.WriteTotalTimeoutConstant = 1000;
    SetCommTimeouts(impl_->h, &to);
    impl_->reader = std::thread([this] {
        std::string buf;
        char chunk[256];
        while (!impl_->stop) {
            DWORD n = 0;
            if (!ReadFile(impl_->h, chunk, sizeof chunk, &n, nullptr)) {  // port closed or unplugged
                if (!impl_->stop) alive = false;
                break;
            }
            if (!n) continue;
            buf.append(chunk, n);
            size_t p;
            while ((p = buf.find('\n')) != std::string::npos) {
                got(buf.substr(0, p));
                buf.erase(0, p + 1);
            }
        }
    });
    DWORD w;
    WriteFile(impl_->h, "\r", 1, &w, nullptr);
}

void SerialLink::do_send(const std::string& cmd) {
    std::string data = "uwb " + cmd + "\r";
    DWORD w = 0;
    if (!WriteFile(impl_->h, data.data(), static_cast<DWORD>(data.size()), &w, nullptr) || w != data.size()) {
        alive = false;
        throw LinkError(std::format("USB write failed (error {})", GetLastError()));
    }
}

void SerialLink::close() {
    if (impl_->h == INVALID_HANDLE_VALUE) return;
    impl_->stop = true;
    if (impl_->reader.joinable()) impl_->reader.join();
    CloseHandle(impl_->h);
    impl_->h = INVALID_HANDLE_VALUE;
}

std::vector<PortInfo> list_serial_ports() {
    std::vector<PortInfo> out;
    HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return out;
    SP_DEVINFO_DATA d{};
    d.cbSize = sizeof d;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &d); ++i) {
        HKEY key = SetupDiOpenDevRegKey(set, &d, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) continue;
        char name[256] = {};
        DWORD size = sizeof name - 1, type = 0;
        LONG rc = RegQueryValueExA(key, "PortName", nullptr, &type, reinterpret_cast<BYTE*>(name), &size);
        RegCloseKey(key);
        if (rc != ERROR_SUCCESS || !starts_with(name, "COM")) continue;
        std::string desc;
        for (DWORD prop : {static_cast<DWORD>(SPDRP_FRIENDLYNAME), static_cast<DWORD>(SPDRP_MFG)}) {
            char buf[512] = {};
            if (SetupDiGetDeviceRegistryPropertyA(set, &d, prop, nullptr, reinterpret_cast<BYTE*>(buf),
                                                  sizeof buf - 1, nullptr)) {
                if (!desc.empty()) desc += ' ';
                desc += buf;
            }
        }
        out.push_back({name, desc});
    }
    SetupDiDestroyDeviceInfoList(set);
    return out;
}

#else  // POSIX

struct SerialLink::Impl {
    int fd = -1;
    std::atomic<bool> stop{false};
    std::thread reader;
};

static speed_t baud_const(int baud) {
    switch (baud) {
        case 9600: return B9600;
        case 19200: return B19200;
        case 38400: return B38400;
        case 57600: return B57600;
        default: return B115200;
    }
}

SerialLink::SerialLink(const std::string& port, int baud) : Link("USB"), impl_(std::make_unique<Impl>()) {
    impl_->fd = ::open(port.c_str(), O_RDWR | O_NOCTTY);
    if (impl_->fd < 0) throw LinkError(std::format("could not open {}", port));
    termios tio{};
    tcgetattr(impl_->fd, &tio);
    cfmakeraw(&tio);
    cfsetispeed(&tio, baud_const(baud));
    cfsetospeed(&tio, baud_const(baud));
    tio.c_cflag |= CLOCAL | CREAD;
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 1;  // 100 ms
    tcsetattr(impl_->fd, TCSANOW, &tio);
    impl_->reader = std::thread([this] {
        std::string buf;
        char chunk[256];
        while (!impl_->stop) {
            ssize_t n = ::read(impl_->fd, chunk, sizeof chunk);
            if (n < 0) {
                if (!impl_->stop) alive = false;
                break;
            }
            if (n == 0) continue;
            buf.append(chunk, static_cast<size_t>(n));
            size_t p;
            while ((p = buf.find('\n')) != std::string::npos) {
                got(buf.substr(0, p));
                buf.erase(0, p + 1);
            }
        }
    });
    (void)!::write(impl_->fd, "\r", 1);
}

void SerialLink::do_send(const std::string& cmd) {
    std::string data = "uwb " + cmd + "\r";
    if (::write(impl_->fd, data.data(), data.size()) != static_cast<ssize_t>(data.size())) {
        alive = false;
        throw LinkError("USB write failed");
    }
}

void SerialLink::close() {
    if (impl_->fd < 0) return;
    impl_->stop = true;
    if (impl_->reader.joinable()) impl_->reader.join();
    ::close(impl_->fd);
    impl_->fd = -1;
}

std::vector<PortInfo> list_serial_ports() {
    std::vector<PortInfo> out;
    // /dev/serial/by-id names carry the maker (usb-SEGGER_J-Link_...).
    if (DIR* d = opendir("/dev/serial/by-id")) {
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            std::string link = std::string("/dev/serial/by-id/") + e->d_name;
            char real[PATH_MAX];
            if (realpath(link.c_str(), real)) out.push_back({real, e->d_name});
        }
        closedir(d);
    }
    if (DIR* d = opendir("/dev")) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (starts_with(n, "ttyACM") || starts_with(n, "ttyUSB") || starts_with(n, "cu.usbmodem")) {
                std::string dev = "/dev/" + n;
                bool seen = false;
                for (auto& p : out) seen = seen || p.device == dev;
                if (!seen) out.push_back({dev, ""});
            }
        }
        closedir(d);
    }
    return out;
}

#endif

SerialLink::~SerialLink() { close(); }

}  // namespace ist
