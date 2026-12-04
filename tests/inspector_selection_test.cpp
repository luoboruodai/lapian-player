#include <QApplication>
#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QTimer>
#include <QWidget>

#include <cstdio>

#include "app/MarkPanel.h"
#include "app/ui/InspectorPanel.h"

namespace {

int failures = 0;

void Check(bool condition, const char* description) {
  std::printf("[%s] %s\n", condition ? " OK " : "FAIL", description);
  failures += condition ? 0 : 1;
}

void SendClick(QWidget* widget, const QPoint& local) {
  QMouseEvent press(QEvent::MouseButtonPress, QPointF(local), QPointF(local),
                    Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(widget, &press);
  QMouseEvent release(QEvent::MouseButtonRelease, QPointF(local), QPointF(local),
                      Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(widget, &release);
}

void SendDrag(QWidget* start_widget, const QPoint& start,
              QWidget* end_widget, const QPoint& end) {
  const QPoint end_at_start =
      start_widget->mapFromGlobal(end_widget->mapToGlobal(end));
  QMouseEvent press(QEvent::MouseButtonPress, QPointF(start), QPointF(start),
                    Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(start_widget, &press);
  QMouseEvent move(QEvent::MouseMove, QPointF(end_at_start),
                   QPointF(end_at_start), Qt::NoButton, Qt::LeftButton,
                   Qt::NoModifier);
  QApplication::sendEvent(start_widget, &move);
  QMouseEvent release(QEvent::MouseButtonRelease, QPointF(end_at_start),
                      QPointF(end_at_start), Qt::LeftButton, Qt::NoButton,
                      Qt::NoModifier);
  QApplication::sendEvent(start_widget, &release);
}

bool InvokeMenu(QWidget* tile, int action_index) {
  bool found = false;
  QTimer::singleShot(20, [&]() {
    auto* menu = tile->window()->findChild<QMenu*>();
    if (menu != nullptr && action_index < menu->actions().size()) {
      found = true;
      menu->actions().at(action_index)->trigger();
      menu->close();
    }
  });
  QTimer::singleShot(200, tile, [tile]() {
    if (auto* menu = tile->window()->findChild<QMenu*>()) {
      menu->close();
    }
  });
  const QPoint local = tile->rect().center();
  QContextMenuEvent context(QContextMenuEvent::Mouse, local,
                            tile->mapToGlobal(local));
  QApplication::sendEvent(tile, &context);
  return found;
}

}  // namespace

int main(int argc, char** argv) {
  qputenv("QT_QPA_PLATFORM", QByteArray("offscreen"));
  QApplication app(argc, argv);
  lapian::ui::InspectorPanel panel;
  panel.resize(360, 610);
  panel.AdoptMarkPanel(new MarkPanel(&panel));
  panel.show();
  panel.SetTab(lapian::ui::InspectorPanel::Tab::kShots);

  QVector<lapian::ui::InspectorPanel::ShotItem> items;
  for (int i = 0; i < 4; ++i) {
    items.push_back({QStringLiteral("/tmp/lapian-inspector-shot-%1.png").arg(i),
                     i, QString()});
  }
  panel.SetShotItems(items);
  QApplication::processEvents();

  QWidget* grid = panel.findChild<QWidget*>(QStringLiteral("v2ShotGrid"));
  const auto tiles = panel.findChildren<QWidget*>(QStringLiteral("v2ShotTile"));
  Check(grid != nullptr && tiles.size() == 4, "截图网格创建四张卡片");
  if (grid == nullptr || tiles.size() != 4) {
    return 1;
  }

  int activated = 0;
  QObject::connect(&panel, &lapian::ui::InspectorPanel::shotActivated,
                   [&](qint64, const QString&) { ++activated; });
  SendClick(tiles[1], tiles[1]->rect().center());
  Check(activated == 1 &&
            panel.SelectedShotPaths() == QStringList{items[1].path},
        "单击截图保留跳帧并选中一张");

  SendDrag(tiles[0], tiles[0]->rect().center(), tiles[3],
           tiles[3]->rect().center());
  Check(panel.SelectedShotPaths().size() == 4, "从卡片拖框选中四张截图");
  Check(activated == 1, "拖框不触发跳帧");

  QStringList removed;
  QObject::connect(&panel, &lapian::ui::InspectorPanel::deleteShotsRequested,
                   [&](const QStringList& paths) { removed = paths; });
  Check(InvokeMenu(tiles[0], 1), "选中卡片打开右键菜单");
  Check(removed.size() == 4 && panel.SelectedShotPaths().size() == 4,
        "右键清理请求保留并传递整组选中截图");

  SendClick(tiles[0], tiles[0]->rect().center());
  QString opened;
  QObject::connect(&panel, &lapian::ui::InspectorPanel::openShotFolderRequested,
                   [&](const QString& path) { opened = path; });
  Check(InvokeMenu(tiles[3], 0), "未选中卡片打开右键菜单");
  Check(opened == items[3].path &&
            panel.SelectedShotPaths() == QStringList{items[3].path},
        "右键未选中卡片改为单选并请求打开它的文件夹");

  SendDrag(grid, QPoint(4, 4), tiles[3], tiles[3]->rect().center());
  Check(panel.SelectedShotPaths().size() == 4, "从网格空白拖框选中截图");
  Check(activated == 2, "空白拖框不触发跳帧");

  panel.SetShotItems({items[0], items[1]});
  Check(panel.SelectedShotPaths().size() == 2,
        "截图列表刷新后移除已不存在的选中路径");
  return failures == 0 ? 0 : 1;
}
