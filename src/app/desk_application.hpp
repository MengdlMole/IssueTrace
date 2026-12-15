#pragma once

class QApplication;
class QQuickWindow;
class AppController;

using DeskEventLoop = int (*)(QApplication&, QQuickWindow*, AppController&);
int runDesk(int argc, char** argv, DeskEventLoop scenario = nullptr);
