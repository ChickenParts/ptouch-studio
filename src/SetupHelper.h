// Client for ptouch-setup-helper (tools/setup-helper): when P-touch Studio runs
// without root, for example in a rootless container, the privileged setup steps
// (scan and pair on a fixed adapter, bind the RFCOMM port, create the CUPS queue)
// are asked of that helper over a unix socket instead of run through bluetoothctl
// and pkexec. Enabled by PTOUCH_SETUP_HELPER=/path/to/helper.sock.
#pragma once

#include <QJsonObject>
#include <QString>

namespace ptouch {

// Is the helper configured? (The socket path is set.)
bool setupHelperEnabled();

// One request, one reply. On a transport failure the reply is
// {"ok": false, "error": "..."} like any refusal from the helper.
QJsonObject setupHelperRequest(const QJsonObject &request, int timeoutMs);

} // namespace ptouch
