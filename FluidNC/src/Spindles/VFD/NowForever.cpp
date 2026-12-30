#include "ModbusVFD.h"

namespace Spindles {
    namespace VFD {
        class NowForever : public ModbusVFD {
        public:
            NowForever() :
                ModbusVFD("NowForever",
                          0xffffffff,                                            // min_rpm
                          0xffffffff,                                            // max_rpm
                          "10 09 00 00 01 02 00 01 > 10 09 00 00 01",            // cw
                          "10 09 00 00 01 02 00 03 > 10 09 00 00 01",            // ccw
                          "10 09 00 00 01 02 00 00 > 10 09 00 00 01",            // off
                          "10 09 01 00 01 02 rpm*100/60 > echo",                 // set_rpm
                          "03 05 02 00 01 > 03 02 rpm%*4",                       // get_rpm
                          "",                                                    // get_min_rpm
                          "03 00 07 00 02 >  03 04 maxrpm*60/100 minrpm*60/100"  // get_max_rpm and min_rpm
                ) {}
        };
        namespace {
            SpindleFactory::DependentInstanceBuilder<VFDSpindle, NowForever> registration("NowForever");
        }
    }
}
