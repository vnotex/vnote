#include <QtTest>

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSemaphore>
#include <QTemporaryDir>

#include <cstdio>
#include <filesystem>
#include <future>
#include <memory>

#include <core/storageownership.h>

using namespace vnotex;

namespace {
using Role = StorageOwnership::Role;

int holdStorage(Role p_role, const QStringList &p_args) {
  StorageOwnership owner(p_role);
  if (!owner.acquireProfile(p_args.at(2), p_args.at(3)) || !owner.reserveRoot(p_args.at(4))) {
    return 2;
  }
  std::puts("ACQUIRED");
  std::fflush(stdout);
  std::getchar(); // The parent closes stdin for a normal release, or kills us to simulate a crash.
  return 0;
}

bool startHolder(QProcess &p_child, Role p_role, const QString &p_app, const QString &p_local,
                 const QString &p_root) {
  const auto mode =
      p_role == Role::Desktop ? QStringLiteral("--desktop") : QStringLiteral("--local");
  p_child.start(QCoreApplication::applicationFilePath(), {mode, p_app, p_local, p_root});
  return p_child.waitForStarted(10000);
}

bool waitForOwnership(QProcess &p_child) {
  QDeadlineTimer deadline(10000);
  while (!p_child.canReadLine()) {
    if (deadline.hasExpired() || !p_child.waitForReadyRead(int(deadline.remainingTime()))) {
      return false;
    }
  }
  return p_child.readLine().trimmed() == QByteArrayLiteral("ACQUIRED");
}

bool available(const QString &p_root) {
  StorageOwnership candidate(Role::Local);
  return candidate.reserveRoot(p_root);
}
} // namespace

namespace tests {
class TestStorageOwnership : public QObject {
  Q_OBJECT

private slots:
  void competingProfilesAndCrashRelease() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto app = dir.filePath(QStringLiteral("app"));
    const auto local = dir.filePath(QStringLiteral("local"));
    const auto otherApp = dir.filePath(QStringLiteral("another-app"));
    const auto otherLocal = dir.filePath(QStringLiteral("another-local"));
    const auto book = dir.filePath(QStringLiteral("notebooks/book"));
    QVERIFY(QDir().mkpath(book));
    QProcess child;
    QVERIFY(startHolder(child, Role::Local, app, local, book));
    QVERIFY(waitForOwnership(child));

    StorageOwnership contender(Role::Local);
    QVERIFY(!contender.acquireProfile(app, otherLocal));
    QVERIFY(!contender.acquireProfile(otherApp, local));
    QVERIFY(!contender.reserveRoot(app));
    QVERIFY(!contender.reserveRoot(local));
    QVERIFY(!contender.reserveRoot(book));
    QVERIFY(!contender.reserveRoot(book + QStringLiteral("/future/child")));
    QVERIFY(!contender.reserveRoot(dir.filePath(QStringLiteral("notebooks"))));
    StorageOwnership disjoint(Role::Local);
    QVERIFY(disjoint.acquireProfile(otherApp, otherLocal)); // No partial profile on failure.
    QVERIFY(disjoint.reserveRoot(dir.filePath(QStringLiteral("notebooks/book-2"))));
    QVERIFY(
        QDir(book).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot));
    QVERIFY(!QFileInfo::exists(app));
    QVERIFY(!QFileInfo::exists(local));

    child.kill();
    QVERIFY(child.waitForFinished(10000));
    QTRY_VERIFY_WITH_TIMEOUT(contender.acquireProfile(app, local), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(contender.reserveRoot(book), 2000);
  }

  void nestedClaimsSurviveFailedPromotion() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto a = dir.filePath(QStringLiteral("a"));
    const auto b = dir.filePath(QStringLiteral("b"));
    const auto first = a + QStringLiteral("/first");
    const auto second = b + QStringLiteral("/second");
    StorageOwnership owner(Role::Local);
    QVERIFY(owner.reserveRoot(first));
    QVERIFY(owner.reserveRoot(second));
    QVERIFY(owner.reserveRoot(second));
    {
      StorageOwnership neighbor(Role::Local);
      QVERIFY(neighbor.reserveRoot(b + QStringLiteral("/neighbor")));
      QVERIFY(!owner.acquireProfile(a, b));
      QVERIFY(available(a + QStringLiteral("/neighbor")));
      QVERIFY(!available(first));
      QVERIFY(!available(second));
    }
    QVERIFY(!available(a));
    QVERIFY(!available(b));
    QVERIFY(owner.acquireProfile(a, b));
    QVERIFY(owner.reserveRoot(a + QStringLiteral("/neighbor")));
    QVERIFY(!available(b + QStringLiteral("/neighbor")));
  }

  void aliasesAcrossCreation() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto base = dir.filePath(QStringLiteral("base"));
    const auto destination = base + QStringLiteral("/Mixed Case/Book");
    QVERIFY(QDir().mkpath(base + QStringLiteral("/sibling")));
    StorageOwnership owner(Role::Local);
    QVERIFY(
        owner.acquireProfile(base + QStringLiteral("/sibling/../Mixed Case/Book/"), destination));
    QVERIFY(!QFileInfo::exists(destination));
    QVERIFY(!available(destination));
    QVERIFY(!available(base));
    QVERIFY(available(base + QStringLiteral("/sibling")));
    QVERIFY(QDir().mkpath(destination));
    QVERIFY(!available(QDir::toNativeSeparators(destination + QStringLiteral("/./"))));
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    QVERIFY(!available(base + QStringLiteral("/mixed case/book")));
#endif
    QVERIFY(!available(destination + QStringLiteral("/child")));
  }

  void symlinkToExistingPrefix() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto target = dir.filePath(QStringLiteral("real"));
    const auto alias = dir.filePath(QStringLiteral("alias"));
    QVERIFY(QDir().mkdir(target));
    std::error_code error;
    std::filesystem::create_directory_symlink(QFileInfo(target).filesystemFilePath(),
                                              QFileInfo(alias).filesystemFilePath(), error);
#ifdef Q_OS_WIN
    if (error) {
      QSKIP("Creating directory symlinks requires Developer Mode or elevated privileges");
    }
#endif
    QVERIFY2(!error, error.message().c_str());
    const auto suffix = QStringLiteral("/missing/book");
    StorageOwnership owner(Role::Local);
    QVERIFY(owner.reserveRoot(alias + suffix));
    QVERIFY(!available(target + suffix));
    QVERIFY(!available(target));
    QVERIFY(QDir().mkpath(target + suffix));
    QVERIFY(!available(target + suffix));
    QVERIFY(owner.reserveRoot(target + suffix));
    QVERIFY(!available(alias));
  }

  void concurrentDynamicOpens() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto root = dir.filePath(QStringLiteral("notebooks"));
    StorageOwnership owner(Role::Local);
    QSemaphore start;
    const auto open = [&](const QString &p_path) {
      return std::async(std::launch::async, [&, path = p_path] {
        start.acquire();
        return owner.reserveRoot(path);
      });
    };
    auto child = open(root + QStringLiteral("/child"));
    auto parent = open(root);
    start.release(2);
    QVERIFY(child.get());
    QVERIFY(parent.get());
    QVERIFY(!available(root + QStringLiteral("/sibling")));
  }

  void desktopPriority_data() {
    QTest::addColumn<bool>("profile");
    QTest::newRow("profile") << true;
    QTest::newRow("notebook ancestor") << false;
  }

  void desktopPriority() {
    QFETCH(bool, profile);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto app = dir.filePath(QStringLiteral("app"));
    const auto local = dir.filePath(QStringLiteral("local"));
    const auto root = dir.filePath(QStringLiteral("notebooks"));
    const auto occupied = profile ? app : root + QStringLiteral("/in-use");
    const auto probe = profile ? local : root + QStringLiteral("/sibling");
    auto active = std::make_unique<StorageOwnership>(Role::Local);
    QVERIFY(active->reserveRoot(occupied));
    QVERIFY(available(probe));
    QProcess child;
    QVERIFY(startHolder(child, Role::Desktop, app, local, root));

    // Wait for observable desktop intent, not a sleep or a child-started notification. The
    // current local lease alone cannot exclude the probe. A new operation must now be denied.
    QTRY_VERIFY_WITH_TIMEOUT(!available(probe), 3000);
    QVERIFY(available(dir.filePath(QStringLiteral("disjoint"))));
    QVERIFY(active->reserveRoot(occupied + QStringLiteral("/finishing")));
    if (!profile) {
      QVERIFY(active->reserveRoot(probe)); // Already admitted under the waiting ancestor.
    } else {
      // A valid local command can exceed the five-second dynamic-open timeout.
      QVERIFY(!child.waitForFinished(5200));
      QVERIFY(!available(probe));
    }
    active.reset();
    QVERIFY(waitForOwnership(child));
    QVERIFY(!available(occupied));
    QVERIFY(!available(probe));
    child.closeWriteChannel();
    QVERIFY(child.waitForFinished(10000));
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QCOMPARE(child.exitCode(), 0);
    QVERIFY(available(occupied));
    QVERIFY(available(probe));
  }
};
} // namespace tests

int main(int argc, char *argv[]) {
  QCoreApplication app(argc, argv);
  const auto args = app.arguments();
  if (args.size() == 5 && args.at(1) == QLatin1String("--desktop")) {
    return holdStorage(Role::Desktop, args);
  }
  if (args.size() == 5 && args.at(1) == QLatin1String("--local")) {
    return holdStorage(Role::Local, args);
  }
  QTEST_SET_MAIN_SOURCE_PATH
  tests::TestStorageOwnership test;
  return QTest::qExec(&test, argc, argv);
}

#include "test_storageownership.moc"
