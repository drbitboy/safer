/** \file safer_local.cpp
  * \brief The MagAO-X safer_local main program.
  */

#include "safer_local.hpp"

int main(int argc, char **argv)
{
   MagAOX::app::safer_local sl;

   return sl.main(argc, argv);
}
