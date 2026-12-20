#include "tee.h"

#include <poll.h>

#include <thread>

bool TeeSink::open(cv::Size size, QString *state, QString *detail) {
    QStringList problems;
    QString firstState;
    for (const auto &out : m_outputs) {
        if (out->isOpen())
            continue;
        QString s, d;
        if (!out->open(size, &s, &d)) {
            if (firstState.isEmpty())
                firstState = s;
            problems << d;
        }
    }
    *state = isOpen() ? QStringLiteral("ok") : firstState;
    *detail = problems.join(QStringLiteral("; "));
    return isOpen();
}

void TeeSink::close() {
    for (const auto &out : m_outputs)
        out->close();
}

bool TeeSink::isOpen() const {
    for (const auto &out : m_outputs)
        if (out->isOpen())
            return true;
    return false;
}

bool TeeSink::complete() const {
    for (const auto &out : m_outputs)
        if (!out->complete())
            return false;
    return true;
}

QString TeeSink::device() const {
    for (const auto &out : m_outputs)
        if (out->isOpen() && !out->device().isEmpty())
            return out->device();
    return {};
}

bool TeeSink::write(const cv::Mat &bgr) {
    bool any = false;
    for (const auto &out : m_outputs) {
        if (!out->isOpen())
            continue;
        // An output that fails is closed and tried again later; the others
        // carry on.
        if (out->write(bgr))
            any = true;
        else
            out->close();
    }
    return any;
}

bool TeeSink::writeAgain() {
    bool any = false;
    for (const auto &out : m_outputs) {
        if (!out->isOpen())
            continue;
        if (out->writeAgain())
            any = true;
        else
            out->close();
    }
    return any;
}

QStringList TeeSink::readers() {
    QStringList all;
    for (const auto &out : m_outputs)
        for (const QString &r : out->readers())
            if (!all.contains(r))
                all << r;
    all.sort(Qt::CaseInsensitive);
    return all;
}

void TeeSink::waitForReaders(int ms) {
    std::vector<pollfd> fds;
    for (const auto &out : m_outputs) {
        if (out->rescanPending())
            ms = std::min(ms, 150);
        if (out->isOpen() && out->readersFd() >= 0)
            fds.push_back({out->readersFd(), POLLIN, 0});
    }
    if (fds.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        return;
    }
    ::poll(fds.data(), fds.size(), ms);
}

QString TeeSink::pipewireState() const {
    for (const auto &out : m_outputs)
        if (!out->pipewireState().isEmpty())
            return out->pipewireState();
    return {};
}
