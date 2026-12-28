// The windows of the live mode: making the list of songs for a service, and playing it.
#pragma once
#include <QDialog>
#include "live/director.h"
#include "live/server.h"

class QCheckBox; class QLabel; class QLineEdit; class QListWidget; class QProgressBar; class QPushButton; class QTableWidget; class QTreeWidget; class QTreeWidgetItem;
namespace tram::shell {
class Setlist : public QDialog {  // Tools > Songs for a service
  Q_OBJECT
 public:
  Setlist(AppContext* ctx, QWidget* parent);
  std::function<void(const QString&)> open;        // the session that was made
  bool make(QString* error);                       // a new session, or the open one brought up to date
  void add(const QString& file);
  QLineEdit* name;
 private:
  void find();
  void fill(int row);
  void take();                                     // what the table says, into the list
  void move(int by);
  AppContext* ctx_;
  json songs_ = json::array();
  bool here_ = false;                              // the open session is a list already
  QListWidget* library_;
  QTableWidget* table_;
  QCheckBox *keep_, *anew_;
  QPushButton* make_;
  QLabel* note_;
};

class LiveWindow : public QDialog {
  Q_OBJECT
 public:
  LiveWindow(AppContext* ctx, live::Director* d, live::Server* s, QWidget* parent);
  std::function<void()> options, edit;
 private:
  void list();
  void now();
  void web();
  void menu(const QPoint& at);
  AppContext* ctx_;
  live::Director* d_;
  live::Server* s_;
  QTreeWidget* tree_;
  QLabel *song_, *section_, *next_, *time_, *address_;
  QProgressBar* bar_;
  QPushButton *play_, *loop_;
  QCheckBox *queue_, *stop_, *web_;
};
void startServer(live::Server* s, QString* error);  // on the port of the options
}  // namespace tram::shell
