#pragma once


namespace csv {
    namespace internals { namespace data_frame { class DataFrameStorage; } }
    template<typename KeyType, typename Storage = internals::data_frame::DataFrameStorage>
    class DataFrame;
    template<typename KeyType>
    class DataFrameColumn;
    template<typename KeyType>
    class DataFrameRow;
}
