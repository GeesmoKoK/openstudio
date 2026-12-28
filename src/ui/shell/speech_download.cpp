#include "speech_download.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include "prep/speech.h"

namespace tram::shell {
SpeechDownload& SpeechDownload::instance() {
  static QPointer<SpeechDownload> one;
  if (!one) { one = new SpeechDownload; one->setParent(qApp); }
  return *one;
}
void SpeechDownload::start(const QUrl& from) {
  if (reply_) return;
  error.clear();
  done = 0;
  got_ = 0;
  sum_.reset();
  const QString to = prep::speechFile();
  QDir().mkpath(QFileInfo(to).absolutePath());
  file_ = std::make_unique<QSaveFile>(to);  // appears under its name only when it is whole and is what it should be
  if (!file_->open(QIODevice::WriteOnly)) { error = file_->errorString(); file_.reset(); emit changed(); return; }
  QNetworkRequest r(from.isEmpty() ? QUrl(QString::fromLatin1(prep::speechModel().url)) : from);
  r.setHeader(QNetworkRequest::UserAgentHeader, "OpenStudio");
  r.setTransferTimeout(30000);
  reply_ = net_.get(r);
  connect(reply_, &QNetworkReply::readyRead, this, &SpeechDownload::take);
  connect(reply_, &QNetworkReply::finished, this, &SpeechDownload::finish);
  emit changed();
}
void SpeechDownload::take() {
  if (!reply_ || !file_) return;
  const QByteArray b = reply_->readAll();
  sum_.addData(b);
  got_ += b.size();
  if (file_->write(b) != b.size()) error = file_->errorString();
  else if (got_ > prep::speechModel().size) error = tr("This is not the expected file");
  const double now = double(got_) / double(prep::speechModel().size);
  const bool tell = int(now * 100) != int(done * 100);
  done = now;
  if (!error.isEmpty()) reply_->abort(); else if (tell) emit changed();
}
void SpeechDownload::finish() {
  if (!reply_) return;
  if (error.isEmpty() && reply_->error() == QNetworkReply::NoError) take();
  if (error.isEmpty() && reply_->error() != QNetworkReply::NoError) error = reply_->error() == QNetworkReply::OperationCanceledError ? tr("Stopped") : reply_->errorString();
  if (error.isEmpty() && (got_ != prep::speechModel().size || sum_.result().toHex() != prep::speechModel().sha256)) error = tr("The file did not arrive whole. Try again");
  if (error.isEmpty() && !file_->commit()) error = file_->errorString();
  file_.reset();  // without a commit nothing is left behind
  reply_->deleteLater();
  reply_ = nullptr;
  emit changed();
}
void SpeechDownload::cancel() { if (reply_) reply_->abort(); }
bool SpeechDownload::remove() { const bool ok = !busy() && QFile::remove(prep::speechFile()); emit changed(); return ok; }
}  // namespace tram::shell
