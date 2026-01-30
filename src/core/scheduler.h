#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <Arduino.h>
#include <vector>
#include "../../config/config.h"
#include "../control/simple_task.h"

class Scheduler
{
private:
    // tasklist
    std::vector<ControlTaskBase *> tasks;
    uint16_t hcfInterval = 1000; // default 1 sec
    uint16_t largestInterval = 0;
    uint64_t cycleTime = 0;

    unsigned long findHCF(unsigned long a, unsigned long b)
    {
        while (b != 0)
        {
            unsigned long temp = b;
            b = a % b;
            a = temp;
        }
        return a;
    }

    void calculateHCF()
    {
        if (tasks.empty())
        {
            hcfInterval = 1000; // Default to 1 second if no tasks are present
            return;
        }

        // Initialize the HCF to the first task's interval
        hcfInterval = tasks[0]->getExecutionInterval();

        // Find the HCF of all task intervals
        for (const auto &task : tasks)
        {
            hcfInterval = findHCF(hcfInterval, task->getExecutionInterval());
        }
    }

public:
    Scheduler(/* args */) {}
    ~Scheduler()
    {
        for (auto task : this->tasks)
        {
            delete task;
        }
    }

    void addTask(ControlTaskBase *task)
    {
        tasks.push_back(task);

        if (task->getExecutionInterval() > largestInterval)
        {
            largestInterval = task->getExecutionInterval();
        }
    }

    void addTask(std::function<void()> task, uint16_t executionInterval)
    {
        tasks.push_back(new SimpleTask(task, executionInterval));

        if (executionInterval > largestInterval)
        {
            largestInterval = executionInterval;
        }
    }

    void loop()
    {
        for (auto task : this->tasks)
        {
            if (cycleTime % task->getExecutionInterval() == 0)
                task->execute();
        }

        cycleTime += hcfInterval;
        if (cycleTime >= largestInterval)
            cycleTime = 0;

        vTaskDelay(hcfInterval / portTICK_PERIOD_MS);
    }
};

#endif
