#include "momoviewwindowcontroller.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

#include <vxcore/vxcore.h>

using namespace vnotex;

namespace {

QString vxcoreErrorText(VxCoreError p_err) {
  const char *msg = vxcore_error_message(p_err);
  return msg ? QString::fromUtf8(msg) : QStringLiteral("Unknown vxcore error");
}

} // namespace

MomoViewWindowController::MomoViewWindowController(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {
  Q_UNUSED(m_services);
}

bool MomoViewWindowController::readDraft(const QString &p_source, MomoDraftInfo *p_draft,
                                         QString *p_error) {
  if (!p_draft) {
    if (p_error) {
      *p_error = tr("Invalid destination pointer");
    }
    return false;
  }
  *p_draft = MomoDraftInfo();
  const QByteArray utf8 = p_source.toUtf8();
  char *outJson = nullptr;
  const VxCoreError err =
      vxcore_momo_read_draft(utf8.constData(), static_cast<size_t>(utf8.size()), &outJson);
  if (err != VXCORE_OK) {
    if (p_error) {
      *p_error = vxcoreErrorText(err);
    }
    return false;
  }
  const QByteArray jsonBytes(outJson ? outJson : "");
  vxcore_string_free(outJson);

  if (jsonBytes.trimmed() == "null") {
    return true;
  }

  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    if (p_error) {
      *p_error = parseError.error != QJsonParseError::NoError
                     ? parseError.errorString()
                     : tr("Unexpected JSON response from Momo draft reader");
    }
    return false;
  }

  const QJsonObject obj = doc.object();
  p_draft->m_valid = true;
  p_draft->m_id = obj.value(QStringLiteral("id")).toString();
  p_draft->m_createdAt = obj.value(QStringLiteral("createdAt")).toString();
  p_draft->m_heading = obj.value(QStringLiteral("heading")).toString();
  p_draft->m_body = obj.value(QStringLiteral("body")).toString();
  const QJsonArray tags = obj.value(QStringLiteral("tags")).toArray();
  for (const auto &tag : tags) {
    if (tag.isString()) {
      p_draft->m_tags.append(tag.toString());
    }
  }
  return true;
}

bool MomoViewWindowController::saveDraft(const QString &p_source, const QString &p_body,
                                         const QString &p_createdAt, const QString &p_id,
                                         QString *p_result, QString *p_error) {
  if (!p_result) {
    if (p_error) {
      *p_error = tr("Invalid destination pointer");
    }
    return false;
  }
  const QByteArray srcUtf8 = p_source.toUtf8();
  const QByteArray bodyUtf8 = p_body.toUtf8();
  const QByteArray tsUtf8 = p_createdAt.toUtf8();
  const QByteArray idUtf8 = p_id.toUtf8();

  char *outContent = nullptr;
  const VxCoreError err = vxcore_momo_save_draft(
      srcUtf8.constData(), static_cast<size_t>(srcUtf8.size()), bodyUtf8.constData(),
      static_cast<size_t>(bodyUtf8.size()), tsUtf8.isEmpty() ? nullptr : tsUtf8.constData(),
      idUtf8.isEmpty() ? nullptr : idUtf8.constData(), &outContent);
  if (err != VXCORE_OK) {
    if (p_error) {
      *p_error = vxcoreErrorText(err);
    }
    return false;
  }
  *p_result = QString::fromUtf8(outContent ? outContent : "");
  vxcore_string_free(outContent);
  return true;
}

bool MomoViewWindowController::appendMemo(const QString &p_source, const QString &p_body,
                                          const QString &p_createdAt, const QString &p_id,
                                          QString *p_result, QString *p_error) {
  if (!p_result) {
    if (p_error) {
      *p_error = tr("Invalid destination pointer");
    }
    return false;
  }
  const QByteArray srcUtf8 = p_source.toUtf8();
  const QByteArray bodyUtf8 = p_body.toUtf8();
  const QByteArray tsUtf8 = p_createdAt.toUtf8();
  const QByteArray idUtf8 = p_id.toUtf8();

  char *outContent = nullptr;
  const VxCoreError err = vxcore_momo_append_memo(
      srcUtf8.constData(), static_cast<size_t>(srcUtf8.size()), bodyUtf8.constData(),
      static_cast<size_t>(bodyUtf8.size()), tsUtf8.isEmpty() ? nullptr : tsUtf8.constData(),
      idUtf8.isEmpty() ? nullptr : idUtf8.constData(), &outContent);
  if (err != VXCORE_OK) {
    if (p_error) {
      *p_error = vxcoreErrorText(err);
    }
    return false;
  }
  *p_result = QString::fromUtf8(outContent ? outContent : "");
  vxcore_string_free(outContent);
  return true;
}

bool MomoViewWindowController::parseDocument(const QString &p_source, QJsonObject *p_result,
                                             QString *p_error) {
  if (!p_result) {
    if (p_error) {
      *p_error = tr("Invalid destination pointer");
    }
    return false;
  }
  const QByteArray srcUtf8 = p_source.toUtf8();
  char *outJson = nullptr;
  const VxCoreError err =
      vxcore_momo_parse(srcUtf8.constData(), static_cast<size_t>(srcUtf8.size()), &outJson);
  if (err != VXCORE_OK) {
    if (p_error) {
      *p_error = vxcoreErrorText(err);
    }
    return false;
  }
  const QByteArray jsonBytes(outJson ? outJson : "");
  vxcore_string_free(outJson);

  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    if (p_error) {
      *p_error = parseError.error != QJsonParseError::NoError
                     ? parseError.errorString()
                     : tr("Unexpected JSON response from Momo parser");
    }
    return false;
  }
  *p_result = doc.object();
  return true;
}

QString MomoViewWindowController::generateMemoId() {
  return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString MomoViewWindowController::currentUtcTimestamp() {
  return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

bool MomoViewWindowController::loadBackingSource(const QString &p_source, MomoDraftInfo *p_draft,
                                                 QString *p_error) {
  MomoDraftInfo draft;
  if (!readDraft(p_source, &draft, p_error)) {
    reset();
    return false;
  }
  m_backingSource = p_source;
  if (draft.m_valid) {
    m_loadedDraftBody = draft.m_body;
    m_draftId = draft.m_id;
    m_draftCreatedAt = draft.m_createdAt;
  } else {
    m_loadedDraftBody.clear();
    m_draftId.clear();
    m_draftCreatedAt.clear();
  }
  if (p_draft) {
    *p_draft = draft;
  }
  return true;
}

void MomoViewWindowController::ensureDraftIdentity() {
  if (m_draftId.isEmpty()) {
    m_draftId = generateMemoId();
  }
  if (m_draftCreatedAt.isEmpty()) {
    m_draftCreatedAt = currentUtcTimestamp();
  }
}

void MomoViewWindowController::clearDraftIdentity() {
  m_draftId.clear();
  m_draftCreatedAt.clear();
}

bool MomoViewWindowController::composeDocumentForSave(const QString &p_composerText,
                                                      QString *p_result, QString *p_error) const {
  return saveDraft(m_backingSource, p_composerText, m_draftCreatedAt, m_draftId, p_result, p_error);
}

bool MomoViewWindowController::prepareSubmission(const QString &p_composerText, QString *p_result,
                                                 QString *p_error) const {
  const QString memoId = m_draftId.isEmpty() ? generateMemoId() : m_draftId;
  const QString timestamp = currentUtcTimestamp();
  return appendMemo(m_backingSource, p_composerText, timestamp, memoId, p_result, p_error);
}

void MomoViewWindowController::commitSubmittedSource(const QString &p_newSource) {
  m_backingSource = p_newSource;
  m_loadedDraftBody.clear();
  m_draftId.clear();
  m_draftCreatedAt.clear();
}

void MomoViewWindowController::reset() {
  m_backingSource.clear();
  m_loadedDraftBody.clear();
  m_draftId.clear();
  m_draftCreatedAt.clear();
}
