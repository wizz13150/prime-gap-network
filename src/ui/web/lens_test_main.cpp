#include "ui/web/pages.h"

int pgnLensTestMain(int argc, char** argv);

int main(int argc, char** argv)
{
    pgn::web::loadPages();
    return pgnLensTestMain(argc, argv);
}
