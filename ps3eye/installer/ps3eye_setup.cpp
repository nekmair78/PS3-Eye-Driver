// PS3 Eye Setup: installs the WinUSB camera driver and registers the
// "PS3 Eye Camera" DirectShow filter. Single self-contained EXE with embedded
// driver package and filter DLL; asks for elevation via UAC.
//
// Silent use:
//   PS3EyeSetup.exe /silent              install (elevated automatically)
//   PS3EyeSetup.exe /silent /uninstall   uninstall

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <shellapi.h>
#include <setupapi.h>
#include <wincrypt.h>

#include "embedded_payload.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

const GUID kCameraInterfaceGuid = {
    0x6e3a21d4, 0x3f5b, 0x4c2e, {0x9d, 0x8a, 0x2b, 0x7c, 0x1e, 0x4f, 0x5a, 0x6d}};

const wchar_t *kFilterClsidText = L"{b3f7a1d2-6c4e-4e9a-9b2f-1c7d5a8e3f21}";
const wchar_t *kVideoInputCategoryText = L"{860bb310-5d01-11d0-bd3b-00a0c911ce86}";
const wchar_t *kFilterDllName = L"ps3eye_dshow.dll";
const wchar_t *kInstallFolderName = L"PS3Eye";

enum : int {
    IDC_INSTALL = 101,
    IDC_UNINSTALL = 102,
    IDC_CLOSE = 103,
    IDC_STATUS = 104,
    IDC_TEXT = 105,
    IDC_TITLE = 106,
};

HWND g_hwnd = nullptr;
HWND g_status = nullptr;
HWND g_installButton = nullptr;
HWND g_uninstallButton = nullptr;
HFONT g_font = nullptr;

std::wstring widen(const std::string &text, UINT codePage = CP_UTF8)
{
    if (text.empty())
        return {};
    int n = MultiByteToWideChar(codePage, 0, text.data(), static_cast<int>(text.size()),
                                nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(codePage, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::string narrow(const std::wstring &text, UINT codePage = CP_ACP)
{
    if (text.empty())
        return {};
    int n = WideCharToMultiByte(codePage, 0, text.data(), static_cast<int>(text.size()),
                                nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(codePage, 0, text.data(), static_cast<int>(text.size()), out.data(), n,
                        nullptr, nullptr);
    return out;
}

std::vector<BYTE> decodeBase64(const char *text)
{
    if (!text || !*text)
        return {};
    const DWORD length = static_cast<DWORD>(std::strlen(text));
    DWORD size = 0;
    if (!CryptStringToBinaryA(text, length, CRYPT_STRING_BASE64, nullptr, &size, nullptr,
                              nullptr))
        return {};
    std::vector<BYTE> out(size);
    DWORD written = size;
    if (!CryptStringToBinaryA(text, length, CRYPT_STRING_BASE64, out.data(), &written, nullptr,
                              nullptr))
        return {};
    out.resize(written);
    return out;
}

bool isElevated()
{
    BOOL admin = FALSE;
    PSID group = nullptr;
    SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&authority, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &group)) {
        CheckTokenMembership(nullptr, group, &admin);
        FreeSid(group);
    }
    return admin != FALSE;
}

bool writeFileBytes(const std::wstring &path, const std::vector<BYTE> &data)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    BOOL ok = data.empty() ||
              WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    CloseHandle(file);
    return ok && written == data.size();
}

std::vector<BYTE> readFileBytes(const std::wstring &path)
{
    std::vector<BYTE> result;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return result;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 &&
        size.QuadPart < 64 * 1024 * 1024) {
        result.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        if (!ReadFile(file, result.data(), static_cast<DWORD>(result.size()), &read, nullptr))
            result.clear();
        else
            result.resize(read);
    }
    CloseHandle(file);
    return result;
}

std::wstring systemDirectory()
{
    wchar_t buffer[MAX_PATH] = {};
    GetSystemDirectoryW(buffer, MAX_PATH);
    return buffer;
}

std::wstring windowsDirectory()
{
    wchar_t buffer[MAX_PATH] = {};
    GetWindowsDirectoryW(buffer, MAX_PATH);
    return buffer;
}

std::wstring tempDirectory()
{
    wchar_t buffer[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, buffer);
    return buffer;
}

std::wstring installDirectory()
{
    wchar_t buffer[MAX_PATH] = {};
    if (!GetEnvironmentVariableW(L"ProgramFiles", buffer, MAX_PATH))
        wcscpy(buffer, L"C:\\Program Files");
    return std::wstring(buffer) + L"\\" + kInstallFolderName;
}

std::wstring filterDllPath()
{
    return installDirectory() + L"\\" + kFilterDllName;
}

std::wstring toLower(std::wstring s)
{
    for (wchar_t &c : s)
        c = static_cast<wchar_t>(towlower(c));
    return s;
}

struct ProcessResult {
    DWORD exitCode = 1;
    std::wstring output;
};

ProcessResult runProcess(const std::wstring &commandLine, DWORD timeoutMs = 120000)
{
    ProcessResult result;
    const std::wstring logPath =
        tempDirectory() + L"ps3eye_process_" + std::to_wstring(GetCurrentProcessId()) + L".log";

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE log = CreateFileW(logPath.c_str(), GENERIC_WRITE | GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) {
        result.exitCode = GetLastError();
        return result;
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = log;
    startup.hStdError = log;
    startup.hStdInput = nullptr;
    PROCESS_INFORMATION process{};
    std::vector<wchar_t> command(commandLine.begin(), commandLine.end());
    command.push_back(L'\0');

    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &startup, &process)) {
        result.exitCode = GetLastError();
        CloseHandle(log);
        DeleteFileW(logPath.c_str());
        return result;
    }

    const DWORD wait = WaitForSingleObject(process.hProcess, timeoutMs);
    if (wait == WAIT_TIMEOUT) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 5000);
        result.exitCode = ERROR_TIMEOUT;
    } else {
        GetExitCodeProcess(process.hProcess, &result.exitCode);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(log);

    std::vector<BYTE> bytes = readFileBytes(logPath);
    DeleteFileW(logPath.c_str());
    if (bytes.size() >= 2 && bytes[0] == 0xff && bytes[1] == 0xfe) {
        result.output.assign(reinterpret_cast<const wchar_t *>(bytes.data() + 2),
                             (bytes.size() - 2) / sizeof(wchar_t));
    } else if (bytes.size() >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf) {
        result.output = widen(std::string(reinterpret_cast<const char *>(bytes.data() + 3),
                                          bytes.size() - 3), CP_UTF8);
    } else {
        result.output = widen(std::string(reinterpret_cast<const char *>(bytes.data()),
                                          bytes.size()), CP_OEMCP);
    }
    return result;
}

bool trustCertificate(const std::vector<BYTE> &certificate)
{
    for (const wchar_t *storeName : {L"Root", L"TrustedPublisher"}) {
        HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                         CERT_SYSTEM_STORE_LOCAL_MACHINE, storeName);
        if (!store)
            return false;
        const BOOL ok = CertAddEncodedCertificateToStore(
            store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, certificate.data(),
            static_cast<DWORD>(certificate.size()), CERT_STORE_ADD_REPLACE_EXISTING, nullptr);
        CertCloseStore(store, 0);
        if (!ok)
            return false;
    }
    return true;
}

void removeOldCertificates()
{
    for (const wchar_t *storeName : {L"Root", L"TrustedPublisher"}) {
        HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                         CERT_SYSTEM_STORE_LOCAL_MACHINE, storeName);
        if (!store)
            continue;
        for (;;) {
            PCCERT_CONTEXT context = CertFindCertificateInStore(
                store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CERT_FIND_SUBJECT_STR_W,
                L"PS3 Eye WinUSB (self-signed)", nullptr);
            if (!context)
                break;
            CertDeleteCertificateFromStore(context);
        }
        CertCloseStore(store, 0);
    }
}

bool cameraInterfacePresent()
{
    HDEVINFO set = SetupDiGetClassDevsW(&kCameraInterfaceGuid, nullptr, nullptr,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE)
        return false;
    SP_DEVICE_INTERFACE_DATA data{};
    data.cbSize = sizeof(data);
    const BOOL present =
        SetupDiEnumDeviceInterfaces(set, nullptr, &kCameraInterfaceGuid, 0, &data);
    SetupDiDestroyDeviceInfoList(set);
    return present != FALSE;
}

bool filterRegistered()
{
    const std::wstring key = std::wstring(L"Software\\Classes\\CLSID\\") + kFilterClsidText +
                             L"\\InprocServer32";
    HKEY handle = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ, &handle) != ERROR_SUCCESS)
        return false;
    RegCloseKey(handle);
    return true;
}

void cleanupTemp(const std::wstring &dir,
                 const std::vector<std::wstring> &files)
{
    for (const std::wstring &file : files)
        DeleteFileW(file.c_str());
    RemoveDirectoryW(dir.c_str());
}

bool installEverything(std::wstring &message)
{
    const std::vector<BYTE> inf = decodeBase64(kInfBase64);
    const std::vector<BYTE> cat = decodeBase64(kCatBase64);
    const std::vector<BYTE> cer = decodeBase64(kCerBase64);
    const std::vector<BYTE> dll = decodeBase64(kDllBase64);
    if (inf.empty() || cat.empty() || cer.empty() || dll.empty()) {
        message = L"Встроенные файлы повреждены (ошибка декодирования).";
        return false;
    }

    const std::wstring tempDir = tempDirectory() + L"ps3eye_setup_" +
                                 std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(tempDir.c_str(), nullptr);
    const std::wstring infPath = tempDir + L"\\ps3eye_winusb.inf";
    const std::wstring catPath = tempDir + L"\\ps3eye_winusb.cat";
    const std::wstring cerPath = tempDir + L"\\ps3eye_driver.cer";
    const std::vector<std::wstring> tempFiles{infPath, catPath, cerPath};

    if (!writeFileBytes(infPath, inf) || !writeFileBytes(catPath, cat) ||
        !writeFileBytes(cerPath, cer)) {
        cleanupTemp(tempDir, tempFiles);
        message = L"Не удалось записать временные файлы драйвера.";
        return false;
    }

    removeOldCertificates();
    if (!trustCertificate(cer)) {
        cleanupTemp(tempDir, tempFiles);
        message = L"Не удалось добавить сертификат драйвера в доверенные хранилища.";
        return false;
    }

    ProcessResult pnp = runProcess(L"\"" + systemDirectory() +
                                   L"\\pnputil.exe\" /add-driver \"" + infPath +
                                   L"\" /install");
    if (pnp.exitCode != 0 && pnp.exitCode != 259) {
        message = L"pnputil не смог установить драйвер (код " +
                  std::to_wstring(pnp.exitCode) + L").\n\n" + pnp.output;
        cleanupTemp(tempDir, tempFiles);
        return false;
    }
    cleanupTemp(tempDir, tempFiles);

    const std::wstring directory = installDirectory();
    CreateDirectoryW(directory.c_str(), nullptr);
    const std::wstring dllPath = filterDllPath();
    if (!writeFileBytes(dllPath, dll)) {
        message = L"Не удалось скопировать DirectShow-фильтр в:\n" + dllPath +
                  L"\n\nВозможно, фильтр используется другой программой. "
                  L"Закройте OBS/Discord/другие приложения с камерой и повторите.";
        return false;
    }

    HMODULE module = LoadLibraryW(dllPath.c_str());
    if (!module) {
        message = L"Не удалось загрузить DirectShow-фильтр (код " +
                  std::to_wstring(GetLastError()) + L").";
        return false;
    }
    using RegisterFn = HRESULT(WINAPI *)();
    auto registerFn = reinterpret_cast<RegisterFn>(
        reinterpret_cast<void *>(GetProcAddress(module, "DllRegisterServer")));
    const HRESULT hr = registerFn ? registerFn() : E_FAIL;
    FreeLibrary(module);
    if (FAILED(hr)) {
        wchar_t buffer[64];
        std::swprintf(buffer, 64, L"0x%08lX", static_cast<unsigned long>(hr));
        message = L"Не удалось зарегистрировать DirectShow-фильтр (HRESULT " +
                  std::wstring(buffer) + L").";
        return false;
    }

    const bool camera = cameraInterfacePresent();
    const bool filter = filterRegistered();
    if (filter) {
        message = L"Готово!\n\n"
                  L"WinUSB-драйвер для PS3 Eye установлен.\n"
                  L"DirectShow-фильтр «PS3 Eye Camera» зарегистрирован.\n\n";
        if (camera)
            message += L"Камера найдена. Запустите Discord/OBS/Zoom и выберите "
                       L"камеру «PS3 Eye Camera».\n";
        else
            message += L"Камера сейчас не подключена — подключите её и переподключите "
                       L"при необходимости.\n";
        message += L"\nАудио камеры работает через стандартное USB Audio-устройство Windows.";
    } else {
        message = L"Драйвер установлен, но DirectShow-фильтр не удалось проверить в реестре.";
    }
    return filter;
}

bool uninstallEverything(std::wstring &message)
{
    const std::wstring directory = installDirectory();
    const std::wstring dllPath = filterDllPath();
    if (GetFileAttributesW(dllPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        HMODULE module = LoadLibraryW(dllPath.c_str());
        if (module) {
            using UnregisterFn = HRESULT(WINAPI *)();
            auto unregisterFn = reinterpret_cast<UnregisterFn>(
                reinterpret_cast<void *>(GetProcAddress(module, "DllUnregisterServer")));
            if (unregisterFn)
                unregisterFn();
            FreeLibrary(module);
        }
        if (!DeleteFileW(dllPath.c_str())) {
            message = L"Не удалось удалить DirectShow-фильтр:\n" + dllPath +
                      L"\n\nЗакройте приложения, использующие камеру, и повторите.";
            return false;
        }
    }
    RemoveDirectoryW(directory.c_str());

    // Find published OEM INFs that belong to our package. This is independent
    // of the Windows display language.
    const std::wstring infDir = windowsDirectory() + L"\\INF\\";
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((infDir + L"oem*.inf").c_str(), &data);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring path = infDir + data.cFileName;
            const std::vector<BYTE> content = readFileBytes(path);
            const std::string text(reinterpret_cast<const char *>(content.data()),
                                   content.size());
            if (text.find("PS3 Eye WinUSB") != std::string::npos) {
                runProcess(L"\"" + systemDirectory() + L"\\pnputil.exe\" /delete-driver \"" +
                           data.cFileName + L"\" /uninstall /force");
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }

    removeOldCertificates();
    message = L"Удаление завершено.\n\n"
              L"DirectShow-фильтр и драйвер PS3 Eye удалены.\n"
              L"Сертификат удалён из доверенных хранилищ.\n"
              L"Аудио-интерфейс камеры не затрагивался.";
    return true;
}

void appendLog(const std::wstring &text)
{
    const std::wstring logPath = tempDirectory() + L"ps3eye_setup.log";
    HANDLE file = CreateFileW(logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    const std::wstring line = text + L"\r\n";
    DWORD written = 0;
    WriteFile(file, line.data(), static_cast<DWORD>(line.size() * sizeof(wchar_t)), &written,
              nullptr);
    CloseHandle(file);
}

// ---------------------------------------------------------------------------
// GUI
// ---------------------------------------------------------------------------

HWND createControl(const wchar_t *className, const wchar_t *text, DWORD style, int x, int y,
                   int w, int h, int id)
{
    HWND control = CreateWindowExW(0, className, text, WS_CHILD | WS_VISIBLE | style, x, y, w,
                                   h, g_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   GetModuleHandleW(nullptr), nullptr);
    if (control && g_font)
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    return control;
}

void setStatus(const std::wstring &text)
{
    if (g_status)
        SetWindowTextW(g_status, text.c_str());
}

void runInstall(HWND hwnd)
{
    EnableWindow(g_installButton, FALSE);
    EnableWindow(g_uninstallButton, FALSE);
    setStatus(L"Установка драйвера и DirectShow-фильтра...");
    UpdateWindow(hwnd);
    std::wstring message;
    const bool ok = installEverything(message);
    appendLog(message);
    setStatus(message);
    EnableWindow(g_installButton, TRUE);
    EnableWindow(g_uninstallButton, TRUE);
    MessageBoxW(hwnd, message.c_str(), ok ? L"PS3 Eye — готово" : L"PS3 Eye — ошибка",
                (ok ? MB_OK : MB_OK | MB_ICONERROR) | MB_ICONINFORMATION);
}

void runUninstall(HWND hwnd)
{
    if (MessageBoxW(hwnd, L"Удалить драйвер PS3 Eye и DirectShow-фильтр?", L"PS3 Eye",
                    MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    EnableWindow(g_installButton, FALSE);
    EnableWindow(g_uninstallButton, FALSE);
    setStatus(L"Удаление...");
    UpdateWindow(hwnd);
    std::wstring message;
    const bool ok = uninstallEverything(message);
    appendLog(message);
    setStatus(message);
    EnableWindow(g_installButton, TRUE);
    EnableWindow(g_uninstallButton, TRUE);
    MessageBoxW(hwnd, message.c_str(), ok ? L"PS3 Eye" : L"PS3 Eye — ошибка",
                ok ? MB_OK | MB_ICONINFORMATION : MB_OK | MB_ICONERROR);
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_CREATE:
        g_hwnd = hwnd;
        g_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        createControl(L"STATIC", L"PS3 Eye — драйвер и DirectShow-фильтр", SS_LEFT, 20, 16, 600,
                      28, IDC_TITLE);
        createControl(L"STATIC",
                      L"Устанавливает WinUSB-драйвер для PlayStation Eye (видео-интерфейс) и "
                      L"регистрирует DirectShow-фильтр «PS3 Eye Camera».\r\n"
                      L"После установки камера появится в OBS, Discord, Zoom и других "
                      L"DirectShow-приложениях.\r\n\r\n"
                      L"Установка выполняется с правами администратора. Аудио-интерфейс камеры "
                      L"не изменяется.",
                      SS_LEFT, 20, 48, 600, 100, IDC_TEXT);
        g_status = createControl(L"STATIC", L"Нажмите «Установить», чтобы начать.",
                                 SS_LEFT | SS_SUNKEN, 20, 158, 600, 150, IDC_STATUS);
        g_installButton = createControl(L"BUTTON", L"Установить", BS_PUSHBUTTON | WS_TABSTOP,
                                        220, 326, 120, 32, IDC_INSTALL);
        g_uninstallButton = createControl(L"BUTTON", L"Удалить",
                                          BS_PUSHBUTTON | WS_TABSTOP, 350, 326, 120, 32,
                                          IDC_UNINSTALL);
        createControl(L"BUTTON", L"Закрыть", BS_PUSHBUTTON | WS_TABSTOP, 480, 326, 120, 32,
                      IDC_CLOSE);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_INSTALL:
            if (HIWORD(wParam) == BN_CLICKED)
                runInstall(hwnd);
            return 0;
        case IDC_UNINSTALL:
            if (HIWORD(wParam) == BN_CLICKED)
                runUninstall(hwnd);
            return 0;
        case IDC_CLOSE:
            if (HIWORD(wParam) == BN_CLICKED)
                DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_DESTROY:
        if (g_font) {
            DeleteObject(g_font);
            g_font = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

int runGui(HINSTANCE instance, int showCommand)
{
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = windowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PS3EyeSetupWindow";
    if (!RegisterClassExW(&wc))
        return 1;

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rect{0, 0, 640, 376};
    AdjustWindowRectEx(&rect, style, FALSE, 0);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"PS3 Eye — установка", style,
                                CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
                                rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
    if (!hwnd)
        return 1;
    ShowWindow(hwnd, showCommand);
    UpdateWindow(hwnd);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

} // namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int showCommand)
{
    bool silent = false;
    bool uninstall = false;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; i++) {
            const std::wstring arg = toLower(argv[i]);
            if (arg == L"/silent" || arg == L"-silent" || arg == L"/install" || arg == L"-install" ||
                arg == L"/uninstall" || arg == L"-uninstall")
                silent = true;
            if (arg == L"/uninstall" || arg == L"-uninstall")
                uninstall = true;
        }
        LocalFree(argv);
    }

    if (!isElevated()) {
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring parameters = silent ? (uninstall ? L"/silent /uninstall" : L"/silent")
                                         : L"";
        SHELLEXECUTEINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_NOCLOSEPROCESS;
        info.lpVerb = L"runas";
        info.lpFile = exePath;
        info.lpParameters = parameters.empty() ? nullptr : parameters.c_str();
        info.nShow = silent ? SW_HIDE : showCommand;
        if (!ShellExecuteExW(&info)) {
            if (!silent) {
                MessageBoxW(nullptr,
                            L"Для установки нужны права администратора.\n"
                            L"Запрос UAC был отменён или завершился ошибкой.",
                            L"PS3 Eye", MB_OK | MB_ICONERROR);
            }
            return 1;
        }
        if (silent && info.hProcess) {
            WaitForSingleObject(info.hProcess, 180000);
            DWORD code = 1;
            GetExitCodeProcess(info.hProcess, &code);
            CloseHandle(info.hProcess);
            return static_cast<int>(code);
        }
        if (info.hProcess)
            CloseHandle(info.hProcess);
        return 0;
    }

    if (silent) {
        std::wstring message;
        const bool ok = uninstall ? uninstallEverything(message) : installEverything(message);
        appendLog(message);
        return ok ? 0 : 1;
    }
    return runGui(instance, showCommand);
}
