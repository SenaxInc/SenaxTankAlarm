// A stand-in for FtpsErrors.h of the FTPS client library (dorkmo/FTPSclientOPTA), which a host
// build has no copy of: the library's error codes, in its order, and its two classifiers, as
// version 0.3.0 has them. The sketch's own code is lifted and reads these.
#ifndef FTP_TRANSFER_TEST_FTPS_ERRORS_H
#define FTP_TRANSFER_TEST_FTPS_ERRORS_H

enum class FtpsError {
  None = 0,
  NetworkNotInitialized,
  BannerReadFailed,
  PbszRejected,
  ProtPRejected,
  TypeRejected,
  PasvParseFailed,
  DataConnectionFailed,
  QuitFailed,
  AuthTlsRejected,
  ControlTlsHandshakeFailed,
  CertValidationFailed,
  DataTlsHandshakeFailed,
  SessionReuseRequired,
  LoginRejected,
  TransferFailed,
  FinalReplyFailed,
  PassiveModeRejected,
  ConnectionFailed,
  DirectoryCreateFailed,
  SizeQueryFailed,
  ListFailed,
  DeleteFailed,
  RenameFailed,
  DirectoryRemoveFailed,
};

static constexpr int kFtpsNsapiNoSocket = -3005;

// true when nothing more can be asked over the session.
inline bool ftpsIsSessionDead(FtpsError err) {
  switch (err) {
    case FtpsError::ConnectionFailed:
    case FtpsError::NetworkNotInitialized:
    case FtpsError::BannerReadFailed:
    case FtpsError::AuthTlsRejected:
    case FtpsError::ControlTlsHandshakeFailed:
    case FtpsError::CertValidationFailed:
    case FtpsError::LoginRejected:
    case FtpsError::PbszRejected:
    case FtpsError::ProtPRejected:
    case FtpsError::TypeRejected:
      return true;
    default:
      return false;
  }
}

// true when a transfer may be tried again over the same session.
inline bool ftpsIsTransferRetriable(FtpsError err, int nsapiCode) {
  if (err == FtpsError::DataConnectionFailed) {
    return nsapiCode == 0 || nsapiCode == kFtpsNsapiNoSocket;
  }
  if (err == FtpsError::DataTlsHandshakeFailed) {
    return true;
  }
  return false;
}

#endif
