#include "detail.hpp"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <stdexcept>
#include <string>

namespace frame3d::detail {

Adapter describe_metal_adapter(Device requested) {
    if (requested == Device::software) {
        throw std::runtime_error("software CPU rendering is not supported on macOS Metal; use --device auto or gpu");
    }
    @autoreleasepool {
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (!dev) {
            throw std::runtime_error("no compatible Metal GPU device is available");
        }
        NSString* ns_name = [dev name];
        std::string name = ns_name ? std::string([ns_name UTF8String]) : "Apple Metal GPU";
        return {std::move(name), Device::hardware};
    }
}

} // namespace frame3d::detail
