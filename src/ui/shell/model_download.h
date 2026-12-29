// The networks that song preparation can use: fetched only when the user asks for them. Goes on while the window is closed.
#pragma once
#include <QCryptographicHash>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QSaveFile>
#include <QWidget>
#include <memory>
#include "prep/models.h"

namespace tram::shell {
class ModelDownload : public QObject {
  Q_OBJECT
 public:
  static ModelDownload& of(const prep::Model& m);
  void start(const QUrl& from = {});    // empty: the usual place
  void cancel();
  bool remove();
  bool busy() const { return reply_; }
  double done = 0;                      // 0..1
  QString error;
 signals:
  void changed();
 private:
  explicit ModelDownload(const prep::Model& m) : model_(m) {}
  void take();
  void finish();
  const prep::Model& model_;
  QNetworkAccessManager net_;
  QPointer<QNetworkReply> reply_;
  std::unique_ptr<QSaveFile> file_;
  QCryptographicHash sum_{QCryptographicHash::Sha256};
  qint64 got_ = 0;
};
// What it is for, a button and how it goes. Offer: only there until the file is.
QWidget* modelRow(const prep::Model& m, const QString& what, const char* name, bool offer);
}  // namespace tram::shell
