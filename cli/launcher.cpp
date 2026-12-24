#if defined(_WIN32)
extern "C" __declspec(dllimport) int frame3d_cli_main(int argc, char** argv);
#else
extern "C" int frame3d_cli_main(int argc, char** argv);
#endif

int main(int argc, char** argv) {
    return frame3d_cli_main(argc, argv);
}
