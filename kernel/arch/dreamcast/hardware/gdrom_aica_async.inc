/* Pin before queue publication. A cancelled queued read can go straight to
   its finalizer without ever entering the transport. */
typedef struct {
    wave_write_t writer;
    bool pinned;
    uint32_t offset;
    uint32_t *publish;
    uint32_t fad;
    size_t sectors;
    gdrom_direct_sector_type_t type;
    uint32_t timeout;
    gdrom_direct_result_t *result;
} aica_read_t;

static void aica_read_release(cdrom_request_t *request,
                              const cdrom_request_status_t *status, void *data) {
    aica_read_t *read = data;

    (void)request;
    (void)status;
    if(read->pinned)
        snd_mem_wave_finish(read->writer, ECANCELED, 0);
    if(read->publish)
        gdrom_direct_aica_discard(read->writer.owner);
    free(read);
}

static int aica_read_execute(cdrom_request_t *request, void *params) {
    aica_read_t *read = *(aica_read_t **)params;
    gdrom_direct_result_t local;
    gdrom_direct_result_t *result = read->result ? read->result : &local;
    int rv = read_sectors_dma_range(SPU_RAM_UNCACHED_BASE + read->offset,
        read->fad, read->sectors, read->type, read->timeout, result,
        GDROM_DMA_DESTINATION_AICA, request);
    int error = rv < 0 ? errno : 0;

    if(!error && direct_request_cancelled(request))
        error = ECANCELED;
    rv = snd_mem_wave_finish(read->writer, error, result->transferred);
    read->pinned = false;
    if(rv < 0)
        return gdrom_direct_failure_result_internal(errno, result);
    if(read->publish) {
        if(gdrom_direct_aica_adopt(read->writer.owner, read->publish) < 0)
            return ERR_SYS;
        read->publish = NULL;
    }
    return ERR_OK;
}

static cdrom_request_t *queue_aica_read(
        uint32_t *publish, gdrom_direct_aica_reservation_t reservation,
        size_t byte_offset, uint32_t fad, size_t sectors,
        gdrom_direct_sector_type_t type, uint32_t timeout,
        gdrom_direct_result_t *result, cdrom_request_callback_t callback,
        void *callback_data) {
    size_t bytes = dma_range_bytes(sectors, type);
    cdrom_request_t *request;
    aica_read_t *read;
    int error;

    if(result)
        memset(result, 0, sizeof(*result));
    if(aica_read_args(fad, sectors, bytes, timeout) < 0)
        return NULL;
    if(bytes > SPU_RAM_SIZE_2MB - AICA_RAM_START) {
        errno = EFBIG;
        return NULL;
    }
    read = calloc(1, sizeof(*read));
    if(!read)
        return NULL;
    if(publish && gdrom_direct_aica_reserve(bytes, &reservation) < 0) {
        free(read);
        return NULL;
    }
    read->publish = publish;
    read->writer.owner = reservation;
    if(snd_mem_wave_begin(reservation, byte_offset, bytes, &read->writer,
                          &read->offset) < 0)
        goto fail;
    read->pinned = true;
    read->fad = fad;
    read->sectors = sectors;
    read->type = type;
    read->timeout = timeout;
    read->result = result;
    request = cdrom_request_submit_executor(CD_CMD_DMAREAD, &read, sizeof(read),
        bytes, bytes, bytes, timeout, aica_read_execute, aica_read_release, read,
        callback, callback_data);
    if(request)
        return request;

fail:
    error = errno;
    aica_read_release(NULL, NULL, read);
    errno = error;
    return NULL;
}

cdrom_request_t *gdrom_direct_load_aica_async(
        uint32_t *sound_offset, uint32_t fad, size_t sectors,
        gdrom_direct_sector_type_t type, uint32_t timeout,
        gdrom_direct_result_t *result, cdrom_request_callback_t callback,
        void *callback_data) {
    if(!sound_offset) {
        errno = EINVAL;
        return NULL;
    }
    return queue_aica_read(sound_offset, 0, 0, fad, sectors, type, timeout,
                           result, callback, callback_data);
}

cdrom_request_t *gdrom_direct_aica_fill_async(
        gdrom_direct_aica_reservation_t reservation, size_t byte_offset,
        uint32_t fad, size_t sectors, gdrom_direct_sector_type_t type,
        uint32_t timeout, gdrom_direct_result_t *result,
        cdrom_request_callback_t callback, void *callback_data) {
    return queue_aica_read(NULL, reservation, byte_offset, fad, sectors, type,
                           timeout, result, callback, callback_data);
}

static void aica_stream_release(cdrom_request_t *request,
                                const cdrom_request_status_t *status, void *data) {
    wave_write_t *writer = data;

    (void)request;
    snd_mem_wave_finish(*writer, status ? status->error : ECANCELED,
                        status ? status->io_completed_bytes : 0);
    free(writer);
}

cdrom_request_t *gdrom_direct_aica_stream_transfer_async(
        cdrom_stream_session_t *session,
        gdrom_direct_aica_reservation_t reservation, size_t byte_offset,
        size_t sectors, uint32_t timeout, cdrom_request_callback_t callback,
        void *callback_data) {
    cdrom_request_t *request;
    wave_write_t *writer;
    uint32_t offset;
    size_t bytes;

    if(!session || !sectors || sectors > GDROM_DIRECT_DMA_MAX_SECTORS) {
        errno = EINVAL;
        return NULL;
    }
    if(aica_context(timeout) < 0)
        return NULL;
    bytes = sectors * GDROM_DIRECT_SECTOR_SIZE;
    writer = malloc(sizeof(*writer));
    if(!writer)
        return NULL;
    if(snd_mem_wave_begin(reservation, byte_offset, bytes, writer, &offset) < 0) {
        free(writer);
        return NULL;
    }
    request = cdrom_stream_session_transfer_aica_internal(session,
        (void *)(SPU_RAM_UNCACHED_BASE + offset), bytes, timeout,
        0, aica_stream_release, writer, callback, callback_data);
    if(!request) {
        int error = errno;
        aica_stream_release(NULL, NULL, writer);
        errno = error;
    }
    return request;
}
