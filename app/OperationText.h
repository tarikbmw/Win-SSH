#pragma once

#include <QString>

#include <cstdint>

class FileOperation;

// Texts about file operations shared by the progress dialog and the history.
namespace OperationText {

QString duration(qint64 seconds);
QString size(std::uint64_t bytes);
// "File 3 of 10      4 MB of 20 MB" for a copy, "Item 12 of 300" for a delete.
QString counts(const FileOperation& op);
// "2 MB/s" or "35 items/s"; empty while not known.
QString rate(const FileOperation& op);
// "Time left: about 1 min 5 s"; empty while not known.
QString timeLeft(const FileOperation& op);
// One line for the history: state, percentage, speed, error.
QString status(const FileOperation& op);

}
