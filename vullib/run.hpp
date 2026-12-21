
#pragma once

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include <iostream>

void sim_nextcycle();
void sim_nextcycle(uint64_t edges);
void sim_execute();
void sim_execute(uint64_t edges);
void sim_commit();

void sim_reset();

void sim_exit();

#define SIMULATION() void sim_main()

#define GLOBAL() inline namespace global

#define TOP(path)

#ifndef PROJECT
#define PROJECT(path)
#endif
