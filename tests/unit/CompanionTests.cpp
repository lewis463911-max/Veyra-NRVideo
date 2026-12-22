// The GTA 6 collectibles companion: progress model, and the panel rendered offscreen
// from the real QML and driven by pointer and keyboard events, without a GPU.
#include "veyra/ui/CompanionModel.h"
#include "veyra/ui/CompanionServer.h"
#include "veyra/ui/CompanionMapItem.h"
#include "veyra/ui/CompanionView.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <cstring>
#include <iostream>
#include <stdexcept>

using namespace veyra;
using ui::CompanionModel;

namespace {
int checks = 0;
void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
    ++checks;
}
const QString kQml = QStringLiteral(VEYRA_PROJECT_ROOT "/qml");
const QString kData = kQml + QStringLiteral("/Veyra/companion/leonida.json");

qint64 have(const CompanionModel& model, const QString& category) {
    for (const auto& c : model.categories())
        if (c.toMap()["id"] == category) return c.toMap()["have"].toLongLong();
    return -1;
}

void modelTests() {
    QTemporaryDir dir;
    const QString file = dir.filePath("sub/companion.json");
    QString first, second;
    {
        CompanionModel model(kData, file);
        check(model.ready(), "bundled list loads");
        check(model.goalsAll() == 35 && model.goalsDone() == 0, "35 goals, none done");
        check(model.categories().size() == 8 && model.category() == "f", "eight categories, flamingos first");
        check(model.data(model.index(0), CompanionModel::HeaderRole).toBool(), "an area header comes first");
        first = model.current()["id"].toString();
        const int left = model.data(model.index(0), CompanionModel::LeftRole).toInt();
        model.gotIt();
        second = model.current()["id"].toString();
        check(second != first && have(model, "f") == 1, "got it ticks and moves on");
        check(model.data(model.index(0), CompanionModel::LeftRole).toInt() == left - 1, "area count goes down");
        model.select(first);
        model.gotIt();
        check(have(model, "f") == 0 && model.current()["id"] == first, "got it again takes the tick back");
        model.collectCurrent();
        model.select(first);
        model.collectCurrent();
        check(have(model, "f") == 1 && model.current()["id"] == second, "the key never takes a tick back");
        const int rows = model.rowCount();
        model.setHideDone(true);
        check(model.rowCount() == rows - 1, "hiding removes the ticked row");
        check(model.setGoal("flamingos", 70) && have(model, "f") == 70, "a typed total includes the ticks");
        model.gotIt();
        check(have(model, "f") == 71, "and later ticks add to it");
        check(model.setGoal("story", 100) && model.goalsDone() == 1, "a typed goal completes");
        check(!model.setGoal("nothing", 1), "unknown goal refused");
        model.setGoal("bank", -5);
        model.setCategory("zz");
        check(model.category() == "f", "unknown category refused");
        model.setOpen(true);
        model.setTab("map");
    }
    {
        CompanionModel model(kData, file);
        check(have(model, "f") == 71 && model.goalsDone() == 1 && model.hideDone() && model.isOpen()
              && model.tab() == "map", "progress and view survive a restart");
        check(!model.apply({{"action", "tick"}, {"id", "nothing"}, {"done", true}}), "phone: unknown entry refused");
        check(!model.apply({{"action", "tick"}, {"id", second}}), "phone: incomplete change refused");
        check(model.apply({{"action", "tick"}, {"id", first}, {"done", false}}) && have(model, "f") == 70, "phone: untick");
        check(model.apply({{"action", "goal"}, {"id", "animals"}, {"value", 100}}) && model.goalsDone() == 2, "phone: goal");
        check(model.state()["done"].toArray().size() == 1, "phone: state lists the ticks");
        for (int i = 0; i < 700; ++i) model.collectCurrent();
        check(have(model, "f") >= 128 && model.current()["done"].toBool(), "the end of a category is stable");
    }
    {
        QFile broken(file);
        check(broken.open(QIODevice::WriteOnly) && broken.write("{oops") > 0, "write damage");
        broken.close();
        CompanionModel model(kData, file);
        check(have(model, "f") == 0, "a damaged file starts empty");
        check(QDir(dir.filePath("sub")).entryList({"*.damaged-*"}).size() == 1, "and is kept aside");
    }
    {
        QFile old(dir.filePath("old.json"));    // written before activities had a list
        check(old.open(QIODevice::WriteOnly) && old.write(R"({"version":1,"done":{},"before":{},"goals":{"gang":15,"bank":3}})") > 0, "write an old file");
        old.close();
        CompanionModel model(kData, old.fileName());
        const auto rows = model.goalGroups()[0].toMap()["rows"].toList();
        check(rows[2].toMap()["have"].toInt() == 15 && rows[3].toMap()["have"].toInt() == 3, "typed numbers survive the update");
        model.select("gang-operation-001");
        model.gotIt();
        check(model.goalGroups()[0].toMap()["rows"].toList()[2].toMap()["have"].toInt() == 16, "ticks on the map add to them");
    }
    CompanionModel missing(dir.filePath("none.json"), dir.filePath("p.json"));
    missing.gotIt();
    missing.setOpen(true);
    check(!missing.ready() && !missing.isOpen(), "no list, no panel, no crash");
}

// Words as the OCR reports them: '|' starts a new row, each word gets its own box.
ui::CompanionPickup::Words words(const QString& text) {
    ui::CompanionPickup::Words out;
    uint32_t line = 0;
    for (const auto& row : text.split('|')) {
        uint32_t x = 900;
        for (const auto& w : row.split(' ', Qt::SkipEmptyParts)) {
            out.push_back({w.toStdWString(), {x, 200 + line * 50 + uint32_t(w.size()) % 3, uint32_t(w.size()) * 18, 36}, line});
            x += uint32_t(w.size()) * 18 + 12;
        }
        ++line;
    }
    return out;
}

void pickupTests() {
    using ui::CompanionPickup;
    QTemporaryDir dir;
    qint64 now = 1'000'000;
    {
        CompanionPickup reader;
        const auto once = [&](const QString& text) { return reader.feed({words(text), {}}, now += 600); };
        const auto both = [&](const QString& text) { return reader.feed({words(text), words(text)}, now += 600); };
        check(once("Cocaine Flamingos 71 / 125").empty(), "one reading is not enough");
        auto events = once("palm Coca1ne Flamlngos 71/125");
        check(events.size() == 1 && events[0].pickup && events[0].count == 71 && !strcmp(events[0].rule->category, "f"),
              "a second one is, through scenery and misread letters");
        check(both("Cocaine Flamingos 71 / 125").empty(), "the same notice is not a second pickup");
        check(both("Cocaine Flamingos 7l / l25").empty(), "nor when a digit reads as a letter");
        check(both("Cocaine Flamingos 72 / 125").size() == 1, "the next number is");
        check(both("Cocaine Flamingos 73 / 100").empty() && both("Vatra 30 / 130").empty() && both("30 / 120").empty(),
              "another total, an ammo count and a bare count are not");
        check(both("Magazine Tattoos 1 of 17").size() == 1, "\"of\" counts like a slash");
        check(both("Luxury Watches|1 / 34").size() == 1, "a count under its label");
        events = both("Luxury Watches 5 / 34|Magazine Tattoos 6 / 17|Magazines, Books & Comics 9 / 27");
        check(events.size() == 3 && !events[0].pickup && !events[1].pickup && !events[2].pickup, "the Progress menu is not a pickup");
        events = both("LANDMARKS SCANNED 3 / 31|WAiNK Curiosities Scanned 4 / 35");
        check(events.size() == 2 && !events[0].pickup && !events[1].pickup, "nor are its own headings");
        check(both("LANDMARKS SCANNED 4 / 31").size() == 1 && both("lamingos 80 / 125").size() == 1, "the end of a label is enough with its total");
        check(both("Dancers 3 / 24").empty(), "unless it could be several");
        both("Under the Bridge complete");
        check(both("Under the Bridge complete").size() == 1, "a message without a count");
        check(both("Under the Bridge complete|Under the Bridge complete").empty()
              && both("Under the Bridge complete|Under the Bridge complete").size() == 1, "a second one below it");
        for (int i = 0; i < 6; ++i) once("nothing here");
        both("Under the Bridge complete");
        check(both("Under the Bridge complete").size() == 1, "and a later one is new");
    }
    const QString file = dir.filePath("auto.json");
    const auto see = [&](CompanionModel& model, const QString& text) {
        for (int i = 0; i < 2; ++i) model.readScreen({words(text), words(text)}, now += 600);
    };
    const auto state = [](const CompanionModel& model) { return model.pickup()["state"].toString(); };
    {
        CompanionModel model(kData, file);
        const QString first = model.current()["id"].toString();
        see(model, "Cocaine Flamingos 71 / 125");
        check(state(model) == "ticked" && model.current()["id"] != first && have(model, "f") == 71,
              "the selected flamingo is ticked and the game's number taken over");
        const QString second = model.current()["id"].toString();
        model.collectCurrent();
        check(model.current()["id"] == second, "the key right after it does not tick another");
        model.undoPickup();
        check(state(model) == "ask" && have(model, "f") == 71 && model.pickup()["choices"].toList().size() == 6, "wrong one: asks which");
        const auto choice = model.pickup()["choices"].toList()[2].toMap()["id"].toString();
        model.choosePickup(choice);
        check(state(model).isEmpty() && have(model, "f") == 71 && model.state()["done"].toArray() == QJsonArray{choice}, "the chosen one is ticked");
        now += 60'000;
        see(model, "clouds");
        model.gotIt();
        const int ticks = int(model.state()["done"].toArray().size());
        see(model, "Cocaine Flamingos 72 / 125");
        check(int(model.state()["done"].toArray().size()) == ticks && have(model, "f") == 72, "ticked by hand and seen: one pickup");

        see(model, "Vice City Narcos 1 / 24|KYLE LEWICKI");
        check(state(model) == "ask" && model.pickup()["choices"].toList().size() == 2, "a card that lies in two places: asks");
        model.dismissPickup();
        see(model, "Vice City Narcos 2 / 24|CARL KASEY");
        check(state(model) == "ticked" && model.pickup()["title"] == "Carl Kasey", "a card by its name");
        see(model, "Ahol Street Art 1 / 112|FRIDGE 25 - OCEAN BEACH");
        check(state(model) == "ticked" && model.pickup()["title"] == "Fridge 25", "street art by its name");
        see(model, "Luxury Watches 1 / 34|+ Crowex Octane 'Orca'");
        check(state(model) == "ticked" && model.pickup()["title"] == "Crowex Octane 'Orca'", "a watch by its name");
        see(model, "N.S. de la Noche 4 / 7|Dragon Pipe");
        check(state(model) == "ticked" && model.pickup()["title"].toString().startsWith("Dragon Pipe"), "a treasure by its name");
        see(model, "Luxury Watches 2 / 34|+ Crowex Ambassador");
        check(state(model) == "ask" && model.pickup()["choices"].toList().size() == 4, "a watch found in four places: asks");
        see(model, "Underwater Discoveries 3 / 33");
        model.dismissPickup();
        check(state(model) == "ask" && model.pickup()["kind"] == "Underwater discovery", "questions wait their turn");
        model.select(model.pickup()["choices"].toList()[4].toMap()["id"].toString());
        model.gotIt();
        check(state(model).isEmpty() && have(model, "u") == 3, "ticking it in the list answers the question");
        model.setAutoTick(false);
        see(model, "Cocaine Flamingos 80 / 125");
        check(have(model, "f") == 72, "off reads nothing");
        model.setAutoTick(true);
    }
    {
        CompanionModel model(kData, file);
        see(model, "Cocaine Flamingos 72 / 125");
        check(state(model).isEmpty() && model.autoTick(), "a number known from last time is not a pickup");
    }
}

void settle(int ms = 120) { QTest::qWait(ms); }

QQuickItem* find(QQuickItem* from, const QString& name) {
    if (from->objectName() == name) return from;
    for (auto* child : from->childItems())
        if (auto* hit = find(child, name)) return hit;
    return nullptr;
}

void viewTests() {
    QTemporaryDir dir;
    CompanionModel model(kData, dir.filePath("p.json"));
    engine::GpuOverlayMailbox mailbox;
    ui::CompanionView::setMailbox(&mailbox);
    const QString shots = qEnvironmentVariable("VEYRA_COMPANION_SHOTS");
    const auto shot = [&](const char* name) {
        const auto image = mailbox.snapshot();
        check(image && image->valid(), "a valid overlay image");
        if (!shots.isEmpty())
            QImage(image->pixels.data(), int(image->rectW), int(image->rectH), int(image->rectW) * 4,
                   QImage::Format_RGBA8888_Premultiplied).save(shots + "/" + name + ".png");
    };
    {
        QQmlApplicationEngine engine;
        engine.addImportPath(kQml);
        ui::CompanionServer phone(model, kQml + "/Veyra/companion", dir.filePath("phone.json"));
        engine.rootContext()->setContextProperty("companion", &model);
        engine.rootContext()->setContextProperty("companionPhone", &phone);
        engine.loadData(R"(
            import QtQuick
            import Veyra
            import VeyraNative
            Window {
                width: 1700; height: 1440; visible: true
                property int stray: 0
                Shortcut { sequence: "5"; onActivated: stray++ }
                Item { id: host; anchors.fill: parent }
                CompanionView {
                    objectName: "view"
                    x: 40; width: 427; height: parent.height
                    canvas: host
                    active: companion.open
                    content: Component { CompanionPanel { onCloseRequested: companion.open = false } }
                }
            }
        )");
        check(!engine.rootObjects().isEmpty(), "host window loads");
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().front());
        auto* view = window->findChild<ui::CompanionView*>("view");
        window->requestActivate();
        settle();
        check(mailbox.serial() == 0, "closed: nothing is drawn");
        model.setOpen(true);
        settle(300);
        auto image = mailbox.snapshot();
        check(image && image->rectW == 427 && image->rectX == 40 && image->rectH == 1440 && image->canvasWidth == 1700, "panel in its place");
        shot("collect");
        settle(900);
        const int idle = view->framesPublished();
        settle(400);
        check(view->framesPublished() == idle, "an idle panel is never drawn again");

        // The window's own hover handler sees nothing over the panel; this keeps the cursor.
        check(!view->pointerActive(), "no pointer yet");
        QTest::mouseMove(window, {200, 700});
        QTest::mouseMove(window, {210, 720});
        settle(40);
        check(view->pointerActive(), "moving over the panel counts as pointer activity");
        QTest::mouseMove(window, {900, 700});
        settle(40);
        check(!view->pointerActive(), "beside it, it does not");

        const auto click = [&](const QString& name, QPointF offset = {}) {
            auto* item = find(view->contentRoot(), name);
            check(item && item->isVisible(), qPrintable("found " + name));
            const QPointF at = view->mapToScene(item->mapToItem(nullptr, QPointF(item->width() / 2, item->height() / 2) + offset));
            QTest::mouseClick(window, Qt::LeftButton, {}, at.toPoint());
            settle();
        };
        const auto wheel = [&](QPoint at, int turns) {
            for (int i = 0; i < std::abs(turns); ++i) {
                QWheelEvent event(at, window->mapToGlobal(at), {}, {0, turns > 0 ? 120 : -120}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
                QCoreApplication::sendEvent(window, &event);
            }
            settle();
        };
        click("companion-got-it");
        check(have(model, "f") == 1, "a click reaches the panel");
        const auto before = model.current()["id"];
        click("companion-skip");
        check(model.current()["id"] != before && have(model, "f") == 1, "skip");
        auto* list = find(view->contentRoot(), "companion-list");
        const double top = list->property("contentY").toDouble();
        wheel({200, 1000}, -5);
        check(list->property("contentY").toDouble() > top, "the wheel scrolls the list");
        click("companion-chip-c");
        check(model.category() == "c", "category chip");
        shot("cards");
        click("companion-tab-map");
        shot("map");
        click("companion-zoom-in");
        click("companion-zoom-in");
        shot("map-zoomed");
        click("companion-map-all");
        shot("map-whole");
        check(!model.everything() && model.pins().size() < 1000, "one type at first");
        click("companion-scope-all");
        check(model.everything() && model.pins().size() == 4723, "everything is on the map");
        shot("map-everything");
        click("companion-map-item");
        shot("map-everything-close");
        click("companion-key-l");
        check(model.pins().size() == 4723 - 1129, "one type is left out");
        click("companion-legend-group-2");
        check(model.pins().size() == 1844, "a whole group is left out");
        shot("map-goals-only");
        click("companion-map-wide");
        check(model.wide(), "the bigger map");
        click("companion-map-wide");
        // A pin picked on the map becomes the current entry, whatever its type.
        auto* ground = find(view->contentRoot(), "companion-ground");
        check(ground != nullptr, "the map is there");
        model.select("basketball-001");
        settle();
        check(model.category() == "h" && model.everything(), "an activity can be the current entry");
        click("companion-scope-one");
        check(model.category() == "f", "one type goes back to the lists");
        click("companion-chip-c");
        wheel({200, 500}, 3);
        const auto pinned = model.current()["id"];
        QTest::mousePress(window, Qt::LeftButton, {}, {200, 500});
        QTest::mouseMove(window, {260, 560});
        QTest::mouseMove(window, {300, 600});
        QTest::mouseRelease(window, Qt::LeftButton, {}, {300, 600});
        settle();
        check(model.current()["id"] == pinned, "dragging the map picks nothing");
        click("companion-tab-goals");
        shot("goals");
        click("companion-goal-gang");
        check(view->hasActiveFocus(), "a number field takes the keyboard");
        QTest::keyClick(window, Qt::Key_1);
        QTest::keyClick(window, Qt::Key_5);
        QTest::keyClick(window, Qt::Key_Return);
        settle();
        check(window->property("stray").toInt() == 0, "typed digits are not shortcuts");
        check(!view->hasActiveFocus(), "Enter gives the keyboard back");
        check(model.goalGroups()[0].toMap()["rows"].toList()[2].toMap()["have"].toInt() == 15, "the typed number counts");
        QTest::keyClick(window, Qt::Key_5);
        check(window->property("stray").toInt() == 1, "shortcuts work again");
        click("companion-goal-bank");
        QTest::keyClick(window, Qt::Key_9);
        QTest::mouseClick(window, Qt::LeftButton, {}, {200, 28});
        settle();
        check(model.goalGroups()[0].toMap()["rows"].toList()[3].toMap()["have"].toInt() == 9, "a click elsewhere commits too");
        shot("goals-typed");
        const double end = find(view->contentRoot(), "companion-goals")->property("contentHeight").toDouble() - find(view->contentRoot(), "companion-goals")->height();
        find(view->contentRoot(), "companion-goals")->setProperty("contentY", end);
        click("companion-phone");
        shot("phone-sheet");
        click("companion-phone-done");
        window->resize(1000, 620);
        model.setTab("list");
        settle(300);
        shot("small-window");
        click("companion-close");
        check(!model.isOpen() && mailbox.serial() == 0, "closing clears the overlay");
        model.setOpen(true);
        settle(300);
        check(mailbox.serial() != 0, "and it opens again");
        window->resize(1700, 1440);
        settle(300);
        qint64 now = 5'000'000;
        const auto see = [&](const QString& text) {
            for (int i = 0; i < 2; ++i) model.readScreen({words(text), words(text)}, now += 600);
            settle(200);
        };
        const int start = int(model.state()["done"].toArray().size());
        const auto ticks = [&] { return int(model.state()["done"].toArray().size()) - start; };
        model.setCategory("f");
        see("Cocaine Flamingos 71 / 125");
        shot("pickup-ticked");
        check(ticks() == 1, "the panel shows a pickup");
        click("companion-pickup-undo");
        shot("pickup-ask");
        check(ticks() == 0, "wrong one takes it back");
        click("companion-pickup-choice-1");
        check(ticks() == 1 && model.pickup().isEmpty(), "and a click picks the right one");
    }
    check(mailbox.serial() == 0, "nothing is left after the window");
    ui::CompanionView::setMailbox(nullptr);
}
QByteArray ask(quint16 port, const QByteArray& request) {
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, port);
    if (!QTest::qWaitFor([&] { return socket.state() == QAbstractSocket::ConnectedState; }, 2000)) return "no connection";
    socket.write(request);
    QTest::qWaitFor([&] { return socket.state() == QAbstractSocket::UnconnectedState; }, 3000);
    return socket.readAll();
}

void phoneTests() {
    QTemporaryDir dir;
    CompanionModel model(kData, dir.filePath("p.json"));
    const QString settings = dir.filePath("phone.json");
    QString key;
    {
        ui::CompanionServer server(model, kQml + "/Veyra/companion", settings);
        server.restore();
        check(!server.isOn() && server.address().isEmpty(), "the phone page is off until asked for");
        server.setOn(true);
        check(server.isOn(), "the phone page starts");
        key = server.key();
        check(key.size() == 10 && server.address().contains(key) && server.qrImage().startsWith("data:image/png"), "address and QR code");
        const QByteArray base = "/" + key.toLatin1() + "/";
        const auto get = [&](const QByteArray& path) { return ask(server.port(), "GET " + path + " HTTP/1.1\r\nHost: x\r\n\r\n"); };
        const auto post = [&](const QByteArray& path, const QByteArray& body) {
            return ask(server.port(), "POST " + path + " HTTP/1.1\r\nHost: x\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        };
        check(get("/").startsWith("HTTP/1.1 404") && get("/aaaaaaaaaa/").startsWith("HTTP/1.1 404")
              && get("/aaaaaaaaaa/state").startsWith("HTTP/1.1 404"), "nothing without the key");
        check(!server.phoneSeen(), "a wrong key is not a phone");
        check(get(base).contains("<title>Leonida"), "the page");
        check(get(base + "leonida.json").contains("CC BY 4.0"), "the list");
        check(get(base + "../../Main.qml").startsWith("HTTP/1.1 404"), "no other file");
        check(get(base + "state").contains("\"goalsAll\":35") && server.phoneSeen(), "the progress");
        check(get(base + "state?r=" + QByteArray::number(model.revision())).startsWith("HTTP/1.1 204"), "nothing new, nothing sent");
        const auto id = model.current()["id"].toString();
        const auto reply = post(base + "change", QJsonDocument(QJsonObject{{"action", "tick"}, {"id", id}, {"done", true}}).toJson());
        check(reply.startsWith("HTTP/1.1 200") && reply.contains(id.toUtf8()) && have(model, "f") == 1, "a tick on the phone counts");
        check(model.current()["id"] != id, "and the panel moves on too");
        check(post(base + "change", "nonsense").startsWith("HTTP/1.1 400"), "nonsense refused");
        check(post("/aaaaaaaaaa/change", "{}").startsWith("HTTP/1.1 404"), "no change without the key");
        check(post(base + "change", QByteArray(5000, 'x')).startsWith("HTTP/1.1 413"), "too large refused");
    }
    ui::CompanionServer again(model, kQml + "/Veyra/companion", settings);
    again.restore();
    check(again.isOn() && again.key() == key, "still on after a restart, same address");
    again.newKey();
    check(again.key() != key, "a new key locks old phones out");
    again.setOn(false);
    check(!again.isOn(), "and off");
}
} // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("VEYRA_TEST_COMPANION_HOST", "127.0.0.1");
    qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    QGuiApplication app(argc, argv);
    qmlRegisterType<ui::CompanionView>("VeyraNative", 1, 0, "CompanionView");
    veyra::ui::CompanionMapItem::setGroundFile(kQml + "/Veyra/companion/leonida-map.json");
    qmlRegisterType<veyra::ui::CompanionMapItem>("VeyraNative", 1, 0, "CompanionMapItem");
    try {
        modelTests();
        pickupTests();
        phoneTests();
        viewTests();
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << " (after " << checks << " checks)\n";
        return 1;
    }
    std::cout << "companion: " << checks << " checks passed\n";
}
