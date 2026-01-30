#ifndef SIMPLE_TASK_H
#define SIMPLE_TASK_H

#include "task_base.h"
#include <functional>

class SimpleTask : public ControlTaskBase
{
private:
    /* data */
    std::function<void()> task;

public:
    SimpleTask(std::function<void()> task, uint16_t interval);
    ~SimpleTask();

    void execute() override;
};

#endif