// The speech model that song preparation can use: fetched only when the user asks for it. Goes on while the options are closed.
#pragma once
#include <QCryptographicHash>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QNetworkReply>
#include <QSaveFile>
#include <memory>

namespace tram::shell {
class SpeechDownload : public QObject {
  Q_OBJECT
 public:
  static SpeechDownload& instance();
  void start(const QUrl& from = {});    // empty: the usual place
  void cancel();
  bool remove();
  bool busy() const { return reply_; }
  double done = 0;                      // 0..1
  QString error;
 signals:
  void changed();
 private:
  void take();
  void finish();
  QNetworkAccessManager net_;
  QPointer<QNetworkReply> reply_;
  std::unique_ptr<QSaveFile> file_;
  QCryptographicHash sum_{QCryptographicHash::Sha256};
  qint64 got_ = 0;
};
}  // namespace tram::shell
