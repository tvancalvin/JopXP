// JopXP - Joplin-format import/export and sync (local folder, WebDAV, Joplin Server, S3, Dropbox, OneDrive).
#pragma once
#include "db.h"
#include <atomic>
#include <functional>

struct ImportResult {
    bool ok = false;
    int notes = 0, folders = 0, tags = 0, resources = 0, skipped = 0;
    std::wstring error;
    std::vector<std::wstring> warnings;
    void add(const ImportResult& other) {
        notes += other.notes; folders += other.folders; tags += other.tags; resources += other.resources; skipped += other.skipped;
        for (const auto& w : other.warnings) warnings.push_back(w);
        if (!other.ok && error.empty()) error = other.error;
    }
    static ImportResult fail(const std::wstring& msg) { ImportResult r; r.error = msg; return r; }
    static ImportResult success() { ImportResult r; r.ok = true; return r; }
};

struct ExportResult {
    bool ok = false;
    int notes = 0, folders = 0, resources = 0;
    std::wstring error;
    static ExportResult fail(const std::wstring& msg) { ExportResult r; r.error = msg; return r; }
};

// ---- Import / export in Joplin formats -------------------------------------
// JEX: tar archive with <id>.md items and resources/<id>.<ext> (Joplin RAW layout).
// It can be imported by Joplin desktop ("Import > JEX") and by JopXP.
ImportResult importJex(Store& store, const std::wstring& jexFile);
ExportResult exportJex(Store& store, const std::wstring& jexFile);

// Import a directory of Markdown files and sub-directories as notebooks.
// A YAML-style front matter block (title, tags, created_time, updated_time) is read if present.
ImportResult importMarkdownDir(Store& store, const std::wstring& dir, const std::wstring& rootNotebookTitle);
// Export each notebook to a directory with .md files (front matter included). Resources go to _resources.
ExportResult exportMarkdownDir(Store& store, const std::wstring& dir);

// Export a directory with one HTML page per notebook + notes and a linked stylesheet.
ExportResult exportHtmlDir(Store& store, const std::wstring& dir);

// Import a Joplin "RAW" export directory (<id>.md files and resources/).
ImportResult importRawDir(Store& store, const std::wstring& dir);

// Import an Evernote export file (*.enex). The notebook is named after the file.
ImportResult importEnex(Store& store, const std::wstring& enexFile);
// Import one HTML file or a folder of HTML files. Sub-folders become notebooks.
ImportResult importHtmlFiles(Store& store, const std::wstring& path);
// Import one plain-text file or a folder of plain-text files. Sub-folders become notebooks.
ImportResult importTextFiles(Store& store, const std::wstring& path);
// Import an unzipped Notion "Markdown & CSV" export folder. CSV files become Markdown tables.
ImportResult importNotionFiles(Store& store, const std::wstring& dir);

// ---- Sync ------------------------------------------------------------------
struct SyncConfig {
    // target: "none", "folder" (Joplin sync target in a shared/local folder), "webdav",
    //         "joplinserver" (or "joplincloud"), "s3", "dropbox", "onedrive"
    std::wstring target = L"none";
    std::wstring folderPath;
    std::wstring url, username, password;
    bool allowSelfSigned = false;
    // S3-compatible storage (AWS S3, MinIO, Wasabi, ...).
    std::wstring s3Bucket, s3Region, s3Endpoint, s3AccessKey, s3SecretKey;
    bool s3ForcePathStyle = true;
    // Dropbox (user's own app: app key, app secret, refresh token).
    std::wstring dropboxAppKey, dropboxAppSecret, dropboxRefreshToken;
    // OneDrive / Microsoft Graph (user's own app: client ID, optional secret, refresh token).
    std::wstring oneDriveClientId, oneDriveClientSecret, oneDriveRefreshToken;
    // Optional endpoint overrides, used by tests and private deployments.
    std::wstring s3ApiBase, dropboxApiBase, dropboxContentBase, dropboxOAuthBase;
    std::wstring oneDriveGraphBase, oneDriveAuthBase;
    // End-to-end encryption (Joplin E2EE, sync format version 3).
    bool e2eeEnabled = false;
    std::wstring e2eePassword;
};

struct SyncResult {
    bool ok = false;
    bool cancelled = false;
    int uploaded = 0, downloaded = 0, deletedLocal = 0, deletedRemote = 0, conflicts = 0;
    std::wstring error;
    // New refresh token if the sync target rotated it (OneDrive).
    std::wstring rotatedRefreshToken;
    std::wstring summary() const;
};

struct SyncCallbacks {
    // Called from the sync thread with short human-readable status lines.
    std::function<void(const std::wstring&)> progress;
    // Polled often. Return true to stop as soon as possible.
    std::function<bool()> cancelled;
};

// Synchronise local store with a Joplin sync target (version 3, plain or end-to-end encrypted).
// Supports local folders, WebDAV (Nextcloud, ownCloud, Apache/nginx WebDAV, etc.),
// Joplin Server / Joplin Cloud, S3-compatible storage, Dropbox and OneDrive.
SyncResult syncWithTarget(Store& store, const SyncConfig& cfg, const SyncCallbacks& cb);

// Check that a WebDAV URL and credentials can be reached (PROPFIND depth 0).
bool testWebDav(const SyncConfig& cfg, std::wstring& error);

// Log in to a Joplin Server and check that the item API can be reached.
bool testJoplinServer(const SyncConfig& cfg, std::wstring& error);

// Return true when the selected sync target has all required fields.
bool syncTargetConfigured(const SyncConfig& cfg);

// Check S3-compatible storage, Dropbox and OneDrive settings.
bool testS3(const SyncConfig& cfg, std::wstring& error);
bool testDropbox(const SyncConfig& cfg, std::wstring& error);
bool testOneDrive(const SyncConfig& cfg, std::wstring& error);
