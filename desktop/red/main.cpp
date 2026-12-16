#include "window.h"
int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication app(argc, argv);
    Red::setup(app);
    QCommandLineParser args;
    args.setApplicationDescription("Red — просмотр документов, таблиц и PDF");
    args.addHelpOption();
    args.addVersionOption();
    QCommandLineOption print({"p", "print"}, "Открыть окно печати без отправки на принтер.");
    args.addOption(print);
    args.addPositionalArgument("файл", "Файл для просмотра или несколько файлов для печати", "[файл…]");
    args.process(app);
    Red::Window window;
    const auto files = args.positionalArguments();
    if (args.isSet(print) || files.size() > 1) {
        window.show();
        QTimer::singleShot(0, &window, [&window, files] { window.printFiles(files); });
    } else if (files.isEmpty())
        window.show();
    else
        window.open(files.first(), true);
    return app.exec();
}
