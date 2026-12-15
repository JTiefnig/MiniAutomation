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
    uint32_t hcfInterval = 1000; // tick of the scheduler loop (HCF of all task intervals)
    uint32_t cycleLength = 0;    // LCM of all task intervals, cycleTime wraps here
    uint32_t cycleTime = 0;
    TickType_t lastWakeTime = 0;
    // Tasks are added from setup() while the control loop already runs on
    // another task, so the task list is guarded.
    SemaphoreHandle_t tasksMutex;

    static uint32_t findHCF(uint32_t a, uint32_t b)
    {
        while (b != 0)
        {
            uint32_t temp = b;
            b = a % b;
            a = temp;
        }
        return a;
    }

    // Recompute tick (HCF) and cycle length (LCM) from all task intervals.
    void recalculate()
    {
        hcfInterval = 0;
        cycleLength = 1;
        for (const auto &task : tasks)
        {
            uint32_t interval = task->getExecutionInterval();
            hcfInterval = findHCF(hcfInterval, interval);
            cycleLength = cycleLength / findHCF(cycleLength, interval) * interval;
        }
        if (hcfInterval == 0)
        {
            hcfInterval = 1000; // Default to 1 second if no tasks are present
            cycleLength = 1000;
        }
        cycleTime = 0;
    }

public:
    Scheduler(/* args */) : tasksMutex(xSemaphoreCreateMutex()) {}
    ~Scheduler()
    {
        for (auto task : this->tasks)
        {
            delete task;
        }
    }

    void addTask(ControlTaskBase *task)
    {
        if (task == nullptr || task->getExecutionInterval() == 0)
        {
            Serial.println("Scheduler: ignoring task with interval 0");
            return;
        }
        xSemaphoreTake(tasksMutex, portMAX_DELAY);
        tasks.push_back(task);
        recalculate();
        xSemaphoreGive(tasksMutex);
    }

    void addTask(std::function<void()> task, uint16_t executionInterval)
    {
        addTask(new SimpleTask(task, executionInterval));
    }

    void loop()
    {
        if (lastWakeTime == 0)
            lastWakeTime = xTaskGetTickCount();

        xSemaphoreTake(tasksMutex, portMAX_DELAY);
        for (auto task : this->tasks)
        {
            if (cycleTime % task->getExecutionInterval() == 0)
                task->execute();
        }

        cycleTime += hcfInterval;
        if (cycleTime >= cycleLength)
            cycleTime = 0;
        const uint32_t tick = hcfInterval;
        xSemaphoreGive(tasksMutex);

        // Fixed-rate wait: execution time of the tasks does not add drift.
        // If the tasks overran the tick, vTaskDelayUntil returns immediately.
        TickType_t period = pdMS_TO_TICKS(tick);
        if (period == 0)
            period = 1;
        vTaskDelayUntil(&lastWakeTime, period);
    }
};

#endif
