#include "Singularity.h"
#include <QCursor>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QIcon>
#include <QKeyEvent>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLTexture>
#include <QOpenGLWindow>
#include <QPainter>
#include <QScreen>
#include <QTimer>
#include <memory>

namespace chubby {
namespace {
// No network, input forwarding or live capture beyond the event horizon.
class Singularity final : public QOpenGLWindow, protected QOpenGLFunctions {
    QImage lastFrame;
    QElapsedTimer clock;
    QOpenGLShaderProgram lens;
    std::unique_ptr<QOpenGLTexture> picture, duck;
    QPointF centre{0.5, 0.5};

public:
    Singularity(const QRect &area, const QImage &frame) : lastFrame(frame)
    {
        setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        setGeometry(area);
        setCursor(Qt::BlankCursor);
        connect(this, &QWindow::visibleChanged, this, [this](bool shown) {
            if (!shown) deleteLater();
        });
        connect(this, &QOpenGLWindow::frameSwapped, this, [this] { requestUpdate(); });
        QTimer::singleShot(13000, this, &QWindow::close);
    }

    ~Singularity() override
    {
        if (isValid()) makeCurrent();
    }

private:
    void keyPressEvent(QKeyEvent *key) override
    {
        if (key->key() == Qt::Key_Escape || key->key() == Qt::Key_Q) close();
    }

    void mousePressEvent(QMouseEvent *) override { close(); }

    void initializeGL() override
    {
        initializeOpenGLFunctions();
        if (!lens.addShaderFromSourceCode(QOpenGLShader::Vertex,
            "attribute vec2 position; varying vec2 uv; void main(){"
            "uv = position * vec2(0.5,-0.5) + 0.5; gl_Position = vec4(position,0,1); }") ||
            !lens.addShaderFromSourceFile(QOpenGLShader::Fragment, ":/ui/Singularity.frag") || !lens.link()) {
            QTimer::singleShot(0, this, &QWindow::close);
            return;
        }
        QImage mascot(92, 128, QImage::Format_RGBA8888);
        mascot.fill(Qt::transparent);
        QPainter painter(&mascot);
        QGuiApplication::windowIcon().paint(&painter, mascot.rect());
        painter.end();
        picture = std::make_unique<QOpenGLTexture>(lastFrame);
        picture->setWrapMode(QOpenGLTexture::ClampToEdge);
        duck = std::make_unique<QOpenGLTexture>(mascot);
        duck->setMagnificationFilter(QOpenGLTexture::Nearest);
        clock.start();
    }

    void paintGL() override
    {
        if (!picture || !lens.bind()) return;
        const auto mouse = mapFromGlobal(QCursor::pos());
        if (QRect(QPoint(), size()).contains(mouse))
            centre += (QPointF(double(mouse.x()) / width(), double(mouse.y()) / height()) - centre) * 0.065;
        lens.setUniformValue("centre", centre);
        lens.setUniformValue("aspect", float(width()) / height());
        lens.setUniformValue("time", clock.elapsed() / 1000.f);
        picture->bind(0);
        duck->bind(1);
        lens.setUniformValue("picture", 0);
        lens.setUniformValue("duck", 1);
        const GLfloat triangle[] = {-1,-1, 3,-1, -1,3};
        lens.enableAttributeArray("position");
        lens.setAttributeArray("position", GL_FLOAT, triangle, 2);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        lens.disableAttributeArray("position");
        lens.release();
    }
};
}

std::function<void()> captureMirror(HWND viewer)
{
    RECT client{};
    POINT origin{};
    if (viewer != GetForegroundWindow() || IsIconic(viewer) ||
        !GetClientRect(viewer, &client) || !ClientToScreen(viewer, &origin)) return {};
    const QPoint corner(origin.x, origin.y);
    const auto screen = QGuiApplication::screenAt(corner);
    if (!screen) return {};
    const auto scale = screen->devicePixelRatio();
    const QRect area(corner, QSize(client.right, client.bottom) / scale);
    if (!screen->geometry().contains(area) || area.isEmpty()) return {};
    const auto frame = screen->grabWindow(WId(viewer)).toImage();
    if (frame.isNull() || viewer != GetForegroundWindow()) return {};
    return [area, frame] {
        auto hole = new Singularity(area, frame);
        hole->show();
        hole->requestActivate();
    };
}
}
