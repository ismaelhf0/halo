#pragma once

#include "control.h"
#include "engine.h"

#include <QObject>
#include <QSet>
#include <QTimer>

#include <memory>

// Runs the engine as a service: builds it on the real camera, virtual camera
// and model, keeps the settings file, answers the control socket, and marks
// the run healthy for the crash guard once it has lasted.
class EngineHost : public QObject {
    Q_OBJECT

public:
    struct Options {
        QString settingsPath;
        QString socketPath;
        QString crashFile;
        bool forceSafeMode = false;
    };

    explicit EngineHost(const Options &options, QObject *parent = nullptr);
    // For tests: an engine already built on fakes.
    EngineHost(const Options &options, std::unique_ptr<Engine> engine, QObject *parent = nullptr);
    ~EngineHost() override;

    // Starts the engine and the socket. False with `error` when the socket
    // is taken by another engine.
    bool start(QString *error);
    Engine *engine() const { return m_engine.get(); }

    QJsonObject handle(const QJsonObject &request, quintptr client);
    QJsonObject snapshot() const;

    static Options defaultOptions();

private:
    Options m_options;
    std::unique_ptr<Engine> m_engine;
    ControlServer m_server;
    QSet<quintptr> m_holds;
    QTimer m_healthy;
    QTimer m_broadcast;
};
