#pragma once
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

namespace mr
{
bool validMrId(const QString &token);

class Credentials : public QWidget
{
  public:
    Credentials(QLineEdit &input, QWidget *parent);

  private:
    QLineEdit &input;
    QPushButton save{"保存"}, forget{"クリア"};
    QLabel feedback;
    void store(const QString &token);
};
} // namespace mr
