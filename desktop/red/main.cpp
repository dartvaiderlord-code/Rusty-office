#include "window.h"
int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication app(argc, argv);
    Red::setup(app);
    QCommandLineParser args;
    args.setApplicationDescription("Red — просмотр документов, таблиц и PDF");
    args.addHelpOption();
    args.addVersionOption();
    args.addPositionalArgument("файл", "Файл для просмотра", "[файл]");
    args.process(app);
    if (args.positionalArguments().size() > 1)
        args.showHelp(1);
    Red::Window window;
    if (args.positionalArguments().isEmpty())
        window.show();
    else
        window.open(args.positionalArguments().first(), true);
    return app.exec();
}
