# Header-only: exposes common/stomplink_proto.h (shared with the Daisy
# firmware and the host-side tests) as an IDF component.
idf_component_register(INCLUDE_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../common")
