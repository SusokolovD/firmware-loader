/*!
 * \file Progress.java
 * \brief Сообщения о выполнении длительных операций с памятью.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

/*! \brief Получатель прогресса из рабочего потока. */
interface Progress
{
    /*! \brief Передать количество обработанных единиц, объём и описание шага. */
    void update(int completed, int total, String label);
}
