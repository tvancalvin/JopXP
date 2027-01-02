// JopXP - SQLite note store (Joplin-compatible concepts and field names)
#pragma once
#include "util.h"
#include <string>
#include <vector>
#include <cstdint>

struct sqlite3;

struct Folder {
    std::wstring id, title, parentId;
    int64_t created = 0, updated = 0, userCreated = 0, userUpdated = 0;
};

struct Tag {
    std::wstring id, title;
    int64_t created = 0, updated = 0, userCreated = 0, userUpdated = 0;
};

struct Note {
    std::wstring id, parentId, title, body;
    int64_t created = 0, updated = 0, userCreated = 0, userUpdated = 0;
    int64_t todoDue = 0, todoCompleted = 0, deletedTime = 0;
    bool isConflict = false, isTodo = false, favorite = false;
    int markupLanguage = 1;
    std::wstring source = L"jopxp", sourceApplication = L"net.jopxp";
};

struct NoteTag {
    std::wstring id, noteId, tagId;
    int64_t created = 0, updated = 0;
};

struct Resource {
    std::wstring id, title, mime, filename, fileExtension;
    int64_t size = 0, created = 0, updated = 0, userCreated = 0, userUpdated = 0, blobUpdated = 0;
};

struct Revision {
    std::wstring id, noteId, parentId, title, body;
    int64_t created = 0, updated = 0;
};

struct Deletion {
    int type = 0;
    std::wstring id;
    int64_t deletedTime = 0;
};

struct NoteQuery {
    enum Scope { All, Folder, Tag, Favorites, Conflicts, Trash, Search };
    Scope scope = All;
    std::wstring arg;
    std::wstring sort = L"updated"; // updated, created, title
    bool desc = true;
};

struct BackupInfo {
    std::wstring name, path;
    int64_t size = 0;
    int64_t modified = 0;
};

struct Stats {
    int notes = 0, folders = 0, tags = 0, resources = 0;
    int trash = 0, favorites = 0, conflicts = 0, todos = 0;
};

class Store {
public:
    Store();
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    bool open(const std::wstring& dataDir, std::wstring* err = nullptr);
    void close();
    bool isOpen() const { return db_ != nullptr; }
    std::wstring dataDir() const { return dataDir_; }
    std::wstring resourceDir() const { return dataDir_.empty() ? L"" : util::joinPath(dataDir_, L"resources"); }
    const std::wstring& lastError() const { return lastError_; }

    bool seedIfEmpty();
    std::wstring getSetting(const std::wstring& key, const std::wstring& def = L"") const;
    void setSetting(const std::wstring& key, const std::wstring& value);
    int getIntSetting(const std::wstring& key, int def) const;
    void setIntSetting(const std::wstring& key, int value);

    // Notebooks
    std::vector<Folder> folders() const;
    Folder folder(const std::wstring& id) const;
    std::wstring addFolder(const std::wstring& title, const std::wstring& parentId = L"");
    bool renameFolder(const std::wstring& id, const std::wstring& title);
    bool moveFolder(const std::wstring& id, const std::wstring& newParentId);
    bool deleteFolder(const std::wstring& id, int* trashedNotes = nullptr);
    std::vector<std::wstring> descendantFolders(const std::wstring& id) const;

    // Notes
    std::vector<Note> notes(const NoteQuery& q, int limit = 0, int offset = 0) const;
    int countNotes(const NoteQuery& q) const;
    Note note(const std::wstring& id) const;
    std::vector<Note> allNotes() const;
    std::wstring createNote(const std::wstring& parentId, const std::wstring& title = L"", const std::wstring& body = L"");
    bool updateNote(Note& n, bool snapshot = true);
    bool updateNoteFields(const std::wstring& id, const std::wstring& title, const std::wstring& body, bool snapshot = true);
    bool renameNote(const std::wstring& id, const std::wstring& title);
    bool moveNote(const std::wstring& id, const std::wstring& parentId);
    bool setNoteBody(const std::wstring& id, const std::wstring& body, bool snapshot = true);
    bool setFavorite(const std::wstring& id, bool fav);
    bool setTodo(const std::wstring& id, bool todo);
    bool setTodoCompleted(const std::wstring& id, bool completed);
    bool deleteNote(const std::wstring& id);          // move to Trash
    bool restoreNote(const std::wstring& id);
    bool deleteNotePermanently(const std::wstring& id);
    int emptyTrash();
    bool duplicateNote(const std::wstring& id, std::wstring* newId = nullptr);
    int noteCountInFolder(const std::wstring& folderId, bool includeTrash = false) const;

    // Tags
    std::vector<Tag> tags() const;
    Tag tag(const std::wstring& id) const;
    std::wstring addTag(const std::wstring& title);
    bool renameTag(const std::wstring& id, const std::wstring& title);
    bool deleteTag(const std::wstring& id);
    std::vector<Tag> tagsForNote(const std::wstring& noteId) const;
    std::vector<std::wstring> tagIdsForNote(const std::wstring& noteId) const;
    void setNoteTags(const std::wstring& noteId, const std::vector<std::wstring>& tagIds);
    int countNotesWithTag(const std::wstring& tagId) const;
    std::vector<std::pair<std::wstring, int>> tagCounts() const;

    // Resources (attachments)
    std::vector<Resource> resources() const;
    Resource resource(const std::wstring& id) const;
    std::wstring resourcePath(const Resource& r) const;
    std::wstring resourcePath(const std::wstring& id) const;
    std::wstring addResourceFromFile(const std::wstring& noteId, const std::wstring& filePath, std::wstring* err = nullptr);
    std::wstring addResourceFromData(const std::wstring& noteId, const std::wstring& fileName, const std::string& data, std::wstring* err = nullptr);
    std::vector<Resource> resourcesForNote(const std::wstring& noteId) const;
    bool deleteResource(const std::wstring& id);
    void syncNoteResources(const std::wstring& noteId);
    void setResourceOcr(const std::wstring& resourceId, const std::wstring& text);
    std::wstring resourceOcr(const std::wstring& resourceId) const;

    // Local manual note order (not synced)
    bool setCustomOrder(const std::vector<std::wstring>& noteIds);

    // Local database backups
    std::wstring backupDir() const { return dataDir_.empty() ? L"" : util::joinPath(dataDir_, L"backups"); }
    std::vector<BackupInfo> listBackups() const;
    bool backupNow(const std::wstring& prefix = L"jopxp-backup-", int keep = 10, std::wstring* err = nullptr);
    bool restoreBackup(const std::wstring& path, std::wstring* err = nullptr);
    bool checkAppVersion(const std::wstring& currentVersion);
    bool syncUpdateBackupPending() const;
    bool backupBeforeSyncIfPending(int keep, std::wstring* err = nullptr);

    // History
    std::vector<Revision> revisions(const std::wstring& noteId) const;
    Revision revision(const std::wstring& id) const;
    bool saveRevision(const std::wstring& noteId, const std::wstring& title, const std::wstring& body);
    bool restoreRevision(const std::wstring& revisionId);
    int pruneRevisions(const std::wstring& noteId);

    Stats stats() const;

    // Joplin object types: 1 note, 2 folder, 4 resource, 5 tag, 6 note_tag, 13 revision
    bool importFolder(const Folder& f);
    bool importNote(const Note& n);
    bool importTag(const Tag& t);
    bool importNoteTag(const NoteTag& nt);
    bool importResource(const Resource& r);
    bool importRevision(const Revision& r);
    bool removeItemRaw(int type, const std::wstring& id);
    std::vector<NoteTag> noteTags() const;

    // Sync bookkeeping
    int64_t syncTime(int type, const std::wstring& id) const;
    void setSyncTime(int type, const std::wstring& id, int64_t t);
    void clearSyncTimes();
    bool recordDeletion(int type, const std::wstring& id, int64_t t);
    void clearDeletion(int type, const std::wstring& id);
    std::vector<Deletion> deletions() const;

    sqlite3* handle() const { return db_; }

private:
    bool exec(const std::wstring& sql) const;
    bool migrate();
    std::wstring newId() const { return util::uuid32(); }
    void setError(const std::wstring& context) const;

    sqlite3* db_ = nullptr;
    std::wstring dataDir_;
    mutable std::wstring lastError_;
};
