// app/tests/test_fileopen.cpp
//
// "Open With" on macOS arrives as a QFileOpenEvent on the QApplication, never
// on argv. These send the same event Qt's Cocoa plugin sends, through the same
// relay main() installs, so the path Finder and anyfileqt take is the one under
// test -- including the cold-launch case where the event beats the window.
#include <QApplication>
#include <QFile>
#include <QFileOpenEvent>
#include <QTemporaryDir>

#include "aced/grammar.h"
#include "acedqt/editorwidget.h"
#include "app/fileopenrelay.h"
#include "app/mainwindow.h"
#include "app/settings.h"
#include "harness.h"

using anyedit::FileOpenRelay;
using anyedit::MainWindow;
using anyedit::Settings;

namespace {

aced::Grammar &corpus() {
    static aced::Grammar g;
    static bool once = g.loadFile(ACED_GRAMMARS_PATH);
    (void)once;
    return g;
}

QString writeFile(const QTemporaryDir &dir, const QString &name, const QByteArray &body) {
    const QString p = dir.filePath(name);
    QFile f(p);
    f.open(QIODevice::WriteOnly);
    f.write(body);
    return p;
}

void sendOpen(const QString &path) {
    QFileOpenEvent e(path);
    QCoreApplication::sendEvent(qApp, &e);
}

struct Fixture {
    QTemporaryDir cfg, files;
    Settings s;
    FileOpenRelay relay;
    Fixture() {
        qputenv("ANYEDITQT_CONFIG_DIR", cfg.path().toLocal8Bit());
        s.load(nullptr);
        qApp->installEventFilter(&relay);
    }
    ~Fixture() {
        qApp->removeEventFilter(&relay);
        qunsetenv("ANYEDITQT_CONFIG_DIR");
    }
};

}  // namespace

TEST(an_open_event_after_launch_opens_the_file) {
    Fixture f;
    MainWindow w(&corpus(), &f.s);
    w.newTab();
    f.relay.attach(&w);
    const QString p = writeFile(f.files, "r1.conf", "hostname r1\n");
    sendOpen(p);
    CHECK_EQ(w.tabCount(), 1);
    CHECK_EQ(w.pathAt(0).toStdString(), p.toStdString());
    CHECK_EQ(w.currentEditor()->text().toStdString(), std::string("hostname r1\n"));
}

TEST(an_open_event_before_the_window_exists_is_held_and_replayed) {
    Fixture f;
    const QString p = writeFile(f.files, "early.txt", "x\n");
    sendOpen(p);
    CHECK_EQ(f.relay.pending().size(), 1);
    MainWindow w(&corpus(), &f.s);
    w.newTab();  // what main() does when argv is empty
    f.relay.attach(&w);
    CHECK(f.relay.pending().isEmpty());
    CHECK_EQ(w.tabCount(), 1);
    CHECK_EQ(w.pathAt(0).toStdString(), p.toStdString());
}

TEST(an_edited_untitled_tab_is_not_replaced) {
    Fixture f;
    MainWindow w(&corpus(), &f.s);
    w.newTab();
    w.editorAt(0)->setText("scratch");
    f.relay.attach(&w);
    sendOpen(writeFile(f.files, "b.txt", "b\n"));
    CHECK_EQ(w.tabCount(), 2);
    CHECK_EQ(w.editorAt(0)->text().toStdString(), std::string("scratch"));
}

TEST(a_second_open_of_the_same_file_focuses_its_tab) {
    Fixture f;
    MainWindow w(&corpus(), &f.s);
    w.newTab();
    f.relay.attach(&w);
    const QString a = writeFile(f.files, "a.txt", "a\n");
    const QString b = writeFile(f.files, "b.txt", "b\n");
    sendOpen(a);
    sendOpen(b);
    CHECK_EQ(w.tabCount(), 2);
    sendOpen(a);
    CHECK_EQ(w.tabCount(), 2);
    CHECK_EQ(w.currentEditor(), w.editorAt(0));
}

TEST(argv_and_an_open_event_for_the_same_file_open_it_once) {
    // Cocoa can hand a command-line file back as an open event as well.
    Fixture f;
    MainWindow w(&corpus(), &f.s);
    const QString p = writeFile(f.files, "dup.txt", "d\n");
    w.openExternal(p);
    f.relay.attach(&w);
    sendOpen(p);
    CHECK_EQ(w.tabCount(), 1);
}
