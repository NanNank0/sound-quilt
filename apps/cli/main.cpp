#include "soundquilt/version.hpp"
#include <iostream>
int main() {
	std::cout << "SoundQuilt v" << soundquilt::version() << '\n';
	return 0;
}