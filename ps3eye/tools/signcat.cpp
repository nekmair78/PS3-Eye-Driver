// Sign a driver catalog (.cat) without installing the signing key into a
// user certificate store.
//
// Usage: signcat <catalog.cat> <certificate.pfx> [password]
//
// The PFX is imported into memory with PKCS12_NO_PERSIST_KEY and the catalog
// is signed through mssign32!SignerSign. This is useful in restricted
// environments where importing a key into the user profile is not allowed.

#include <windows.h>
#include <wincrypt.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// --- Minimal declarations from mssign32.h (not shipped by MinGW-w64) -------

#define SIGNER_SUBJECT_FILE 1
#define SIGNER_CERT_STORE 2
#define SIGNER_CERT_POLICY_STORE 1
#define SIGNER_CERT_POLICY_CHAIN 2
#define SIGNER_NO_ATTR 0

typedef struct _SIGNER_FILE_INFO {
    DWORD cbSize;
    LPCWSTR pwszFileName;
    HANDLE hFile;
} SIGNER_FILE_INFO, *PSIGNER_FILE_INFO;

typedef struct _SIGNER_SUBJECT_INFO {
    DWORD cbSize;
    DWORD *pdwIndex;
    DWORD dwSubjectChoice;
    union {
        SIGNER_FILE_INFO *pSignerFileInfo;
    };
} SIGNER_SUBJECT_INFO, *PSIGNER_SUBJECT_INFO;

typedef struct _SIGNER_CERT_STORE_INFO {
    DWORD cbSize;
    PCCERT_CONTEXT pSigningCert;
    DWORD dwCertPolicy;
    HCERTSTORE hCertStore;
} SIGNER_CERT_STORE_INFO, *PSIGNER_CERT_STORE_INFO;

typedef struct _SIGNER_CERT {
    DWORD cbSize;
    DWORD dwCertChoice;
    union {
        SIGNER_CERT_STORE_INFO *pCertStoreInfo;
    };
    HWND hwnd;
} SIGNER_CERT, *PSIGNER_CERT;

typedef struct _SIGNER_SIGNATURE_INFO {
    DWORD cbSize;
    ALG_ID algidHash;
    DWORD dwAttrChoice;
    union {
        void *pAttrAuthcode;
    };
    void *psAuthenticated;
    void *psUnauthenticated;
} SIGNER_SIGNATURE_INFO, *PSIGNER_SIGNATURE_INFO;

typedef HRESULT (WINAPI *SignerSign_t)(
    SIGNER_SUBJECT_INFO *pSubjectInfo,
    SIGNER_CERT *pSignerCert,
    SIGNER_SIGNATURE_INFO *pSignatureInfo,
    void *pProviderInfo,
    LPCWSTR pwszHttpTimeStamp,
    void *psRequest,
    LPVOID pSipData);

static std::wstring to_wide(const char *s)
{
    if (!s) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 0) n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    std::wstring out(static_cast<size_t>(n > 0 ? n - 1 : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    return out;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        std::fprintf(stderr, "usage: signcat <catalog.cat> <cert.pfx> [password]\n");
        return 2;
    }
    const std::wstring catPath = to_wide(argv[1]);
    const std::wstring pfxPath = to_wide(argv[2]);
    const std::wstring password = to_wide(argc > 3 ? argv[3] : "");

    // Load the PFX into a temporary in-memory certificate store. The private
    // key is not written to the user's key container.
    std::vector<BYTE> pfx;
    {
        HANDLE f = CreateFileW(pfxPath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) {
            std::fprintf(stderr, "cannot open PFX: error %lu\n", GetLastError());
            return 3;
        }
        LARGE_INTEGER size{};
        GetFileSizeEx(f, &size);
        pfx.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        if (!ReadFile(f, pfx.data(), static_cast<DWORD>(pfx.size()), &read, nullptr) ||
            read != pfx.size()) {
            std::fprintf(stderr, "cannot read PFX: error %lu\n", GetLastError());
            CloseHandle(f);
            return 3;
        }
        CloseHandle(f);
    }

    CRYPT_DATA_BLOB blob{};
    blob.cbData = static_cast<DWORD>(pfx.size());
    blob.pbData = pfx.data();
    HCERTSTORE store = PFXImportCertStore(&blob, password.c_str(),
                                         PKCS12_NO_PERSIST_KEY | PKCS12_IMPORT_SILENT);
    if (!store) {
        std::fprintf(stderr, "PFXImportCertStore failed: error %lu\n", GetLastError());
        return 4;
    }

    PCCERT_CONTEXT cert = nullptr;
    PCERT_CONTEXT first = nullptr;
    for (PCCERT_CONTEXT c = nullptr;
         (c = CertEnumCertificatesInStore(store, c)) != nullptr;) {
        if (!first) first = CertDuplicateCertificateContext(c);
        DWORD keyProvInfoSize = 0;
        if (CertGetCertificateContextProperty(c, CERT_KEY_PROV_INFO_PROP_ID,
                                              nullptr, &keyProvInfoSize) ||
            GetLastError() == ERROR_MORE_DATA) {
            cert = CertDuplicateCertificateContext(c);
            break;
        }
    }
    // With PKCS12_NO_PERSIST_KEY the key may be exposed via a CNG property
    // instead of CERT_KEY_PROV_INFO_PROP_ID; fall back to the only cert.
    if (!cert) cert = first;
    if (!cert) {
        std::fprintf(stderr, "no certificate with a private key in PFX\n");
        CertCloseStore(store, 0);
        return 5;
    }

    HMODULE mssign = LoadLibraryW(L"mssign32.dll");
    if (!mssign) {
        std::fprintf(stderr, "cannot load mssign32.dll: error %lu\n", GetLastError());
        return 6;
    }
    auto signerSign = reinterpret_cast<SignerSign_t>(
        reinterpret_cast<void *>(GetProcAddress(mssign, "SignerSign")));
    if (!signerSign) {
        std::fprintf(stderr, "SignerSign entry point not found\n");
        return 6;
    }

    DWORD index = 0;
    SIGNER_FILE_INFO fileInfo{};
    fileInfo.cbSize = sizeof(fileInfo);
    fileInfo.pwszFileName = catPath.c_str();
    fileInfo.hFile = INVALID_HANDLE_VALUE;

    SIGNER_SUBJECT_INFO subject{};
    subject.cbSize = sizeof(subject);
    subject.pdwIndex = &index;
    subject.dwSubjectChoice = SIGNER_SUBJECT_FILE;
    subject.pSignerFileInfo = &fileInfo;

    SIGNER_CERT_STORE_INFO storeInfo{};
    storeInfo.cbSize = sizeof(storeInfo);
    storeInfo.pSigningCert = cert;
    storeInfo.dwCertPolicy = SIGNER_CERT_POLICY_STORE;
    storeInfo.hCertStore = store;

    SIGNER_CERT signerCert{};
    signerCert.cbSize = sizeof(signerCert);
    signerCert.dwCertChoice = SIGNER_CERT_STORE;
    signerCert.pCertStoreInfo = &storeInfo;

    SIGNER_SIGNATURE_INFO sigInfo{};
    sigInfo.cbSize = sizeof(sigInfo);
    sigInfo.algidHash = CALG_SHA_256;
    sigInfo.dwAttrChoice = SIGNER_NO_ATTR;

    HRESULT hr = signerSign(&subject, &signerCert, &sigInfo, nullptr, nullptr,
                            nullptr, nullptr);
    if (FAILED(hr)) {
        std::fprintf(stderr, "SignerSign failed: HRESULT 0x%08lX\n",
                     static_cast<unsigned long>(hr));
        return 7;
    }

    std::printf("signed %s\n", argv[1]);
    CertFreeCertificateContext(cert);
    CertCloseStore(store, 0);
    FreeLibrary(mssign);
    return 0;
}
