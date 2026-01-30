#include "simple_task.h"

SimpleTask::SimpleTask(std::function<void()> task, uint16_t interval) : ControlTaskBase(interval), task(task) {}
SimpleTask::~SimpleTask()
{
}

void SimpleTask::execute()
{
    this->task();
}

uint16_t ControlTaskBase::getExecutionInterval()
{
    return this->interval;
}