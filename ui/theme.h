#pragma once
#include <QFont>

class QApplication;
class QDialog;
class QLineEdit;
class QVBoxLayout;

namespace stars::ui {
QLineEdit* addDialogSearch(QVBoxLayout* layout, const QString& name,
                           const QString& label);
void showSearchDialog(QDialog* dialog);
void applyTheme(QApplication& app);
QFont interBlackFont();
QFont materialSymbolsFont();
void configureSearchField(QLineEdit* field, const QString& accessibleName);
}  // namespace stars::ui
