// Tools > Prepare a song: from a folder of separate tracks to a session of its own in the song library.
#pragma once
#include <QDialog>
#include <QMutex>
#include <QTemporaryDir>
#include <QTimer>
#include <functional>
#include "prep/prepare.h"

class QCheckBox; class QComboBox; class QLabel; class QLineEdit; class QProgressBar; class QPushButton; class QSpinBox; class QStackedWidget; class QTableWidget;
namespace tram::shell {
class SongPrep : public QDialog {
  Q_OBJECT
 public:
  explicit SongPrep(QWidget* parent);
  ~SongPrep() override;
  void start(const QStringList& files, const QString& title);
  QString save(QString* error);            // the session file; empty when it could not be written
  static QString fileName(QString title);  // what a file system takes
  static QString library();                // folder of the songs
  std::function<void(const QString&)> open;     // the session, in the program
  std::function<void()> options;               // where the speech reading is downloaded
  std::shared_ptr<prep::Prepared> result;      // null until read
  prep::Song song() const;                     // as the tables stand
 signals:
  void ready();
 protected:
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dropEvent(QDropEvent* e) override;
 private:
  struct Work { prep::Progress progress; std::atomic<double> at = 0; std::atomic<bool> over = false; QMutex mx; QString text; std::shared_ptr<prep::Prepared> out; std::unique_ptr<QTemporaryDir> dir; };
  void take(const QStringList& paths);
  void poll();
  void show(const QStringList& problems);
  void again();                               // after another meter: bars and sections anew
  void fillSections();
  void addRow(int row, const prep::Section& s);
  prep::Meter meter() const;
  void place(int row);                        // time and doubt of a row
  void finish(bool open);
  std::shared_ptr<Work> work_;
  prep::Song song_;
  QTimer timer_;
  bool filling_ = false;
  QStackedWidget* pages_;
  QLabel *status_, *speech_, *tempo_, *note_;
  QProgressBar* bar_;
  QLineEdit* title_;
  QComboBox *meter_, *names_;
  QSpinBox* first_;
  QTableWidget *sections_, *tracks_;
  QCheckBox* click_;
  QPushButton *save_, *openIt_;
};
}  // namespace tram::shell
