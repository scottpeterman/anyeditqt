// app/fileopenrelay.h
//
// macOS does not put a file on the command line when Finder, the Dock, `open`
// or another application asks for it to be opened. Launch Services sends an
// Apple Event, Qt turns it into a QFileOpenEvent delivered to the QApplication,
// and an application that only reads argv opens an empty untitled tab. That is
// what "Open With" in Finder and in anyfileqt (NSWorkspace openURLs:) did.
//
// The event can arrive before the window exists: the critical/warning message
// boxes in main() run their own event loops, and a cold launch from Finder
// delivers the event during the first spin of any loop. So paths are held
// until attach() and replayed then.
//
// Installed on the QApplication, not on the window, for the same reason. A
// header-only class in the app library so the test binary can drive it with a
// synthetic QFileOpenEvent; on Linux and Windows nothing ever sends one and
// the filter costs a type compare per application-level event.
#pragma once

#include <QCoreApplication>
#include <QEvent>
#include <QFileOpenEvent>
#include <QObject>
#include <QPointer>
#include <QStringList>

#include "app/mainwindow.h"

namespace anyedit {

class FileOpenRelay : public QObject {
public:
    explicit FileOpenRelay(QObject *parent = nullptr) : QObject(parent) {}

    void attach(MainWindow *w) {
        w_ = w;
        const QStringList queued = pending_;
        pending_.clear();
        for (const QString &p : queued) w_->openExternal(p);
    }

    QStringList pending() const { return pending_; }

protected:
    bool eventFilter(QObject *obj, QEvent *e) override {
        if (e->type() != QEvent::FileOpen || obj != QCoreApplication::instance())
            return QObject::eventFilter(obj, e);
        const auto *fe = static_cast<QFileOpenEvent *>(e);
        QString path = fe->file();
        if (path.isEmpty()) path = fe->url().toLocalFile();
        if (path.isEmpty()) return true;
        if (w_)
            w_->openExternal(path);
        else
            pending_ << path;
        return true;
    }

private:
    QPointer<MainWindow> w_;
    QStringList pending_;
};

}  // namespace anyedit
