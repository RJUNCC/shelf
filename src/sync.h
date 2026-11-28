#pragma once

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariant>
#include <memory>

class Annotations;
class Cards;
class FilePicker;
class Library;
class Outlines;
class QThread;
class Workspaces;

namespace SyncEngine {
struct State;
struct Cache;
struct Output;
} // namespace SyncEngine

// Keeps the library, reading places, highlights and notes, flashcards,
// outlines and workspaces the same on the user's computers, through a
// folder that OneDrive, Google Drive, Dropbox or Syncthing already keeps in
// sync. Nothing goes anywhere else.
//
// In the folder ("Shelf" inside the one chosen):
//   devices/<device>/<group>.json   what this computer knows, by group
//                                   (library, cards, outlines, notes-<book>,
//                                   ws-<workspace>), and device.json
//   files/<hash>.<ext>              books and slides, one copy each
//
// Each computer writes only its own devices/ folder, so the cloud never
// sees two computers change one file. Everything is kept as small pieces
// (a book's place, one highlight, one card, one deck), each with the time
// it last changed; merging takes the newest of each, and a deletion is a
// piece with no value, so it travels too. A computer notices its own
// changes by comparing what is on disk with what it saw last time.
//
// A round reads and writes files on a worker thread and hands back what
// to change here; the changes are made on this thread through the stores,
// each only if what it replaces hasn't changed meanwhile (else it waits
// for the next round).
class Sync : public QObject {
    Q_OBJECT
    // The sync folder, or empty when sync is off.
    Q_PROPERTY(QString folder READ folder NOTIFY changed)
    // "off", "working", "idle", "waiting" (files still on their way from
    // another computer) or "failed".
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    // When the last round finished (ms since the epoch), or 0.
    Q_PROPERTY(double lastSync READ lastSync NOTIFY changed)
    // The other computers: [{name, system, lastSync}].
    Q_PROPERTY(QVariantList devices READ devices NOTIFY changed)
    // Bytes of books and slides in the folder.
    Q_PROPERTY(double usedBytes READ usedBytes NOTIFY changed)

public:
    // `dataDir` and `configFile` are injectable so tests never touch the
    // user's own; by default the data folder is the library's and the
    // settings (this computer's id and the folder) live outside it, so a
    // backup restored on another computer doesn't make it a twin.
    Sync(Library *library, Annotations *annotations, Cards *cards, Workspaces *workspaces, Outlines *outlines,
         FilePicker *picker, const QString &configFile = {}, QObject *parent = nullptr);
    ~Sync() override;

    QString folder() const;
    QString state() const { return folder().isEmpty() ? QStringLiteral("off") : m_state; }
    QString message() const { return m_message; }
    double lastSync() const;
    QVariantList devices() const { return m_devices; }
    double usedBytes() const { return m_usedBytes; }
    QString deviceId() const;

    Q_INVOKABLE void chooseFolder();
    // Turns sync on with this folder ("Shelf" inside it, unless it is one).
    Q_INVOKABLE void setFolder(const QString &chosen);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void syncNow();
    Q_INVOKABLE void openFolder() const;

    // One whole round on this thread: for tests, and when Shelf closes
    // (then without copying files or changing anything here, just telling
    // the others what changed). Returns false if it failed.
    bool syncBlocking(bool transfers = true, bool apply = true);

    // Where in the chosen folder the sync files go.
    static QString rootFor(const QString &chosen);

signals:
    void changed();

private:
    void start();
    void markDirty();
    void finish(SyncEngine::Output &out, bool apply);
    void applyUnits(SyncEngine::Output &out);
    void saveState();
    void setStatus(const QString &state, const QString &message = {});
    void quit();
    QString dataDir() const;

    Library *m_library;
    Annotations *m_annotations;
    Cards *m_cards;
    Workspaces *m_workspaces;
    Outlines *m_outlines;
    FilePicker *m_picker;
    QString m_configFile;
    std::unique_ptr<SyncEngine::State> m_syncState;
    std::unique_ptr<SyncEngine::Cache> m_cache;
    QThread *m_worker = nullptr;
    bool m_again = false;   // another round wanted when this one ends
    QTimer m_debounce, m_poll;
    QString m_state = "idle", m_message;
    QVariantList m_devices;
    double m_usedBytes = 0;
};
