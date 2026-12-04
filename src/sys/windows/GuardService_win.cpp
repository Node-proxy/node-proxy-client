#include "include/sys/windows/GuardService.hpp"
#include "include/global/Brand.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QSettings>
#include <QtGlobal>

#include <string>

#include <windows.h>
// <windows.h> defines SetPort, which under unity builds clobbers Configs::outbound::SetPort.
#undef SetPort

namespace Sys::GuardService {
    namespace {
        constexpr int kGuardServiceMaxReply = 1 << 20;

        std::wstring guardServicePipeName() {
            return std::wstring(L"\\\\.\\pipe\\") + kServiceName;
        }

        // The running service's process id, 0 when it is not running; *installed says whether the SCM knows it at all.
        DWORD guardServiceProcess(bool *installed) {
            *installed = false;
            const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
            if (manager == nullptr) return 0;
            DWORD pid = 0;
            const SC_HANDLE service = OpenServiceW(manager, kServiceName, SERVICE_QUERY_STATUS);
            if (service != nullptr) {
                *installed = true;
                SERVICE_STATUS_PROCESS status{};
                DWORD needed = 0;
                if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&status), sizeof(status), &needed)
                    && status.dwCurrentState == SERVICE_RUNNING) {
                    pid = status.dwProcessId;
                }
                CloseServiceHandle(service);
            } else {
                // Anything but "no such service" (e.g. access denied) still means it is there.
                *installed = GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST;
            }
            CloseServiceHandle(manager);
            return pid;
        }

        class GuardServiceHandle {
        public:
            explicit GuardServiceHandle(HANDLE handle) : handle_(handle) {}
            ~GuardServiceHandle() {
                if (handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
            }
            GuardServiceHandle(const GuardServiceHandle &) = delete;
            GuardServiceHandle &operator=(const GuardServiceHandle &) = delete;
            HANDLE get() const { return handle_; }

        private:
            HANDLE handle_;
        };

        // One overlapped read or write bounded by the deadline; on timeout the I/O is cancelled and drained before returning.
        bool guardServiceIo(HANDLE pipe, HANDLE event, bool write, void *buffer, DWORD size, DWORD *done, const QElapsedTimer &timer,
                            int timeoutMs) {
            OVERLAPPED overlapped{};
            overlapped.hEvent = event;
            ResetEvent(event);
            *done = 0;
            const BOOL started = write ? WriteFile(pipe, buffer, size, nullptr, &overlapped) : ReadFile(pipe, buffer, size, nullptr, &overlapped);
            if (!started && GetLastError() != ERROR_IO_PENDING) return false;
            const qint64 left = qMax<qint64>(0, timeoutMs - timer.elapsed());
            if (WaitForSingleObject(event, DWORD(left)) != WAIT_OBJECT_0) {
                CancelIoEx(pipe, &overlapped);
                GetOverlappedResult(pipe, &overlapped, done, TRUE);
                return false;
            }
            return GetOverlappedResult(pipe, &overlapped, done, FALSE) != FALSE;
        }
    } // namespace

    bool IsInstalledCopy() {
        const QString appDir = QDir(QCoreApplication::applicationDirPath()).canonicalPath();
        if (appDir.isEmpty()) return false;
        for (const QString &root : {QStringLiteral("HKEY_CURRENT_USER"), QStringLiteral("HKEY_LOCAL_MACHINE")}) {
            const QString key = root + QStringLiteral("\\Software\\") + QStringLiteral(BRAND_EXE);
            const QString installPath = QSettings(key, QSettings::NativeFormat).value(QStringLiteral("InstallPath")).toString();
            if (!installPath.isEmpty() && QDir(installPath).canonicalPath().compare(appDir, Qt::CaseInsensitive) == 0) return true;
        }
        return false;
    }

    bool Installed() {
        bool installed = false;
        guardServiceProcess(&installed);
        return installed;
    }

    Reply Transact(const QByteArray &command, int timeoutMs) {
        Reply reply;
        QElapsedTimer timer;
        timer.start();
        bool installed = false;
        const DWORD servicePid = guardServiceProcess(&installed);
        if (!installed) {
            reply.error = QStringLiteral("the guard service is not installed");
            return reply;
        }
        if (servicePid == 0) {
            reply.error = QStringLiteral("the guard service is not running");
            return reply;
        }

        const std::wstring name = guardServicePipeName();
        HANDLE opened = INVALID_HANDLE_VALUE;
        for (;;) {
            // FILE_WRITE_DATA, not GENERIC_WRITE: the pipe's DACL grants users no FILE_CREATE_PIPE_INSTANCE.
            opened = CreateFileW(name.c_str(), GENERIC_READ | FILE_WRITE_DATA, 0, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (opened != INVALID_HANDLE_VALUE) break;
            const DWORD code = GetLastError();
            if (code != ERROR_PIPE_BUSY || timer.elapsed() >= timeoutMs) {
                reply.error = QStringLiteral("cannot open the guard service's pipe (error %1)").arg(code);
                return reply;
            }
            WaitNamedPipeW(name.c_str(), 500);
        }
        const GuardServiceHandle pipe(opened);

        // Users cannot create instances of the real pipe, but while the service is down anyone could have taken the name.
        ULONG serverPid = 0;
        if (!GetNamedPipeServerProcessId(pipe.get(), &serverPid) || serverPid != servicePid) {
            reply.error = QStringLiteral("the guard service's pipe is served by process %1, not by the service (%2)").arg(serverPid).arg(servicePid);
            return reply;
        }

        const GuardServiceHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (event.get() == nullptr) {
            reply.error = QStringLiteral("cannot create an event (error %1)").arg(GetLastError());
            return reply;
        }
        QByteArray line = command;
        line.replace('\n', ' ');
        line.append('\n');
        DWORD done = 0;
        for (qsizetype offset = 0; offset < line.size(); offset += qsizetype(done)) {
            if (!guardServiceIo(pipe.get(), event.get(), true, line.data() + offset, DWORD(line.size() - offset), &done, timer, timeoutMs)
                || done == 0) {
                reply.error = QStringLiteral("cannot send to the guard service (error %1)").arg(GetLastError());
                return reply;
            }
        }

        QByteArray received;
        char buffer[4096];
        while (!received.contains('\n')) {
            if (received.size() > kGuardServiceMaxReply) {
                reply.error = QStringLiteral("the guard service's reply is too long");
                return reply;
            }
            if (!guardServiceIo(pipe.get(), event.get(), false, buffer, DWORD(sizeof(buffer)), &done, timer, timeoutMs) || done == 0) {
                reply.error = timer.elapsed() >= timeoutMs
                                  ? QStringLiteral("the guard service did not answer within %1 seconds").arg(timeoutMs / 1000)
                                  : QStringLiteral("the guard service closed the pipe (error %1)").arg(GetLastError());
                return reply;
            }
            received.append(buffer, qsizetype(done));
        }
        reply.answered = true;
        reply.json = received.left(received.indexOf('\n')).trimmed();
        return reply;
    }
} // namespace Sys::GuardService
