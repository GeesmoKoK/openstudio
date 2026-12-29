#include "model_download.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <map>

namespace tram::shell {
ModelDownload& ModelDownload::of(const prep::Model& m) {
  static std::map<const prep::Model*, QPointer<ModelDownload>> all;
  auto& one = all[&m];
  if (!one) { one = new ModelDownload(m); one->setParent(qApp); }
  return *one;
}
void ModelDownload::start(const QUrl& from) {
  if (reply_) return;
  error.clear();
  done = 0;
  got_ = 0;
  sum_.reset();
  const QString to = prep::fileOf(model_);
  QDir().mkpath(QFileInfo(to).absolutePath());
  file_ = std::make_unique<QSaveFile>(to);  // appears under its name only when it is whole and is what it should be
  if (!file_->open(QIODevice::WriteOnly)) { error = file_->errorString(); file_.reset(); emit changed(); return; }
  QNetworkRequest r(from.isEmpty() ? QUrl(QString::fromLatin1(model_.url)) : from);
  r.setHeader(QNetworkRequest::UserAgentHeader, "OpenStudio");
  r.setTransferTimeout(30000);
  reply_ = net_.get(r);
  connect(reply_, &QNetworkReply::readyRead, this, &ModelDownload::take);
  connect(reply_, &QNetworkReply::finished, this, &ModelDownload::finish);
  emit changed();
}
void ModelDownload::take() {
  if (!reply_ || !file_) return;
  const QByteArray b = reply_->readAll();
  sum_.addData(b);
  got_ += b.size();
  if (file_->write(b) != b.size()) error = file_->errorString();
  else if (got_ > model_.size) error = tr("This is not the expected file");
  const double now = double(got_) / double(model_.size);
  const bool tell = int(now * 100) != int(done * 100);
  done = now;
  if (!error.isEmpty()) reply_->abort(); else if (tell) emit changed();
}
void ModelDownload::finish() {
  if (!reply_) return;
  if (error.isEmpty() && reply_->error() == QNetworkReply::NoError) take();
  if (error.isEmpty() && reply_->error() != QNetworkReply::NoError) error = reply_->error() == QNetworkReply::OperationCanceledError ? tr("Stopped") : reply_->errorString();
  if (error.isEmpty() && (got_ != model_.size || sum_.result().toHex() != model_.sha256)) error = tr("The file did not arrive whole. Try again");
  if (error.isEmpty() && !file_->commit()) error = file_->errorString();
  file_.reset();  // without a commit nothing is left behind
  reply_->deleteLater();
  reply_ = nullptr;
  emit changed();
}
void ModelDownload::cancel() { if (reply_) reply_->abort(); }
bool ModelDownload::remove() { const bool ok = !busy() && QFile::remove(prep::fileOf(model_)); emit changed(); return ok; }

QWidget* modelRow(const prep::Model& m, const QString& what, const char* name, bool offer) {
  auto* w = new QWidget;
  auto* h = new QHBoxLayout(w);
  h->setContentsMargins(0, 0, 0, 0);
  auto* about = new QLabel(what + ' ' + QObject::tr("(%1 MB from huggingface.co)").arg(m.size / 1000000));
  about->setObjectName("dim");
  about->setWordWrap(true);
  auto* how = new QLabel;
  how->setObjectName(QByteArray(name) + "State");
  auto* get = new QPushButton;
  get->setObjectName(name);
  get->setAutoDefault(false);
  h->addWidget(about, 1);
  h->addWidget(how);
  h->addWidget(get);
  auto* fetch = &ModelDownload::of(m);
  auto state = [=, &m] {
    const bool there = QFileInfo::exists(prep::fileOf(m));
    get->setEnabled(prep::modelsBuilt() || there);
    get->setText(fetch->busy() ? QObject::tr("Stop") : there ? QObject::tr("Remove") : QObject::tr("Download"));
    get->setAccessibleName(get->text() + ": " + what);
    how->setText(fetch->busy() ? QObject::tr("%1 %").arg(int(fetch->done * 100)) : !prep::modelsBuilt() ? QObject::tr("Not possible with this processor, or not in this build") : there ? QObject::tr("Ready") : fetch->error);
    if (offer) w->setVisible(prep::modelsBuilt() && !there);
  };
  state();
  QObject::connect(fetch, &ModelDownload::changed, w, state);
  QObject::connect(get, &QPushButton::clicked, w, [=, &m] { if (fetch->busy()) fetch->cancel(); else if (QFileInfo::exists(prep::fileOf(m))) fetch->remove(); else fetch->start(); });
  return w;
}
}  // namespace tram::shell
