g++ -std=c++20 src/main.cpp -o miniredis

- This command tells the G++ compiler to convert your C++ source code into an executable program.
- Notice that compilation doesn't execute your program. It just creates the executable.

./miniredis

This command runs the executable created in the previous step.


# USING CMake

cmake --build build 
./build/miniredis


# Build 

cmake -S . -B build
cmake --build build