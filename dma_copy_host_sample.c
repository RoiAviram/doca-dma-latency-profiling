/*
 * Copyright (c) 2022 NVIDIA CORPORATION AND AFFILIATES.  All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted
 * provided that the following conditions are met:
 *     * Redistributions of source code must retain the above copyright notice, this list of
 *       conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above copyright notice, this list of
 *       conditions and the following disclaimer in the documentation and/or other materials
 *       provided with the distribution.
 *     * Neither the name of the NVIDIA CORPORATION nor the names of its contributors may be used
 *       to endorse or promote products derived from this software without specific prior written
 *       permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND
 * FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL NVIDIA CORPORATION BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 * BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
 * OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
 * STRICT LIABILITY, OR TOR (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 */

#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <doca_dma.h>
#include <doca_error.h>
#include <doca_log.h>
#include <doca_mmap.h>

#include "dma_common.h"

DOCA_LOG_REGISTER(DMA_COPY_HOST);

/*
 * Saves export descriptor and buffer information into two separate files
 *
 * @export_desc [in]: Export descriptor to write into a file
 * @export_desc_len [in]: Export descriptor length
 * @src_buffer [in]: Source buffer
 * @src_buffer_len [in]: Source buffer length
 * @export_desc_file_path [in]: Export descriptor file path
 * @buffer_info_file_path [in]: Buffer information file path
 * @return: DOCA_SUCCESS on success and DOCA_ERROR otherwise
 */
static doca_error_t save_config_info_to_files(const void *export_desc,
					      size_t export_desc_len,
					      const char *src_buffer,
					      size_t src_buffer_len,
					      char *export_desc_file_path,
					      char *buffer_info_file_path)
{
	FILE *fp;
	uint64_t buffer_addr = (uintptr_t)src_buffer;
	uint64_t buffer_len = (uint64_t)src_buffer_len;

	fp = fopen(export_desc_file_path, "wb");
	if (fp == NULL) {
		DOCA_LOG_ERR("Failed to create the DMA copy file");
		return DOCA_ERROR_IO_FAILED;
	}

	if (fwrite(export_desc, 1, export_desc_len, fp) != export_desc_len) {
		DOCA_LOG_ERR("Failed to write all data into the file");
		fclose(fp);
		return DOCA_ERROR_IO_FAILED;
	}

	fclose(fp);

	fp = fopen(buffer_info_file_path, "w");
	if (fp == NULL) {
		DOCA_LOG_ERR("Failed to create the DMA copy file");
		return DOCA_ERROR_IO_FAILED;
	}

	fprintf(fp, "%" PRIu64 "\n", buffer_addr);
	fprintf(fp, "%" PRIu64 "", buffer_len);

	fclose(fp);

	return DOCA_SUCCESS;
}

/*
 * Run DOCA DMA Host copy sample
 *
 * @pcie_addr [in]: Device PCI address
 * @src_buffer [in]: Source buffer to copy
 * @src_buffer_size [in]: Buffer size
 * @export_desc_file_path [in]: Export descriptor file path
 * @buffer_info_file_name [in]: Buffer info file path
 * @return: DOCA_SUCCESS on success and DOCA_ERROR otherwise
 */
doca_error_t dma_copy_host(const char *pcie_addr,
			   char *src_buffer,
			   size_t src_buffer_size,
			   char *export_desc_file_path,
			   char *buffer_info_file_name)
{
	struct program_core_objects state = {0};
	const void *export_desc;
	size_t export_desc_len;
	int enter = 0;
	doca_error_t result, tmp_result;
	/* Timing — CLOCK_MONOTONIC is unaffected by NTP/wall-clock adjustments */
	struct timespec t_setup_start, t_export_start, t_export_end,
			t_file_start, t_file_end, t_setup_end;
	double export_ms, file_ms, total_ms;

	/* Mark the start of the entire host-side setup sequence */
	clock_gettime(CLOCK_MONOTONIC, &t_setup_start);

	/* Allocate resources */
	result = allocate_dma_host_resources(pcie_addr, &state);
	if (result != DOCA_SUCCESS) {
		DOCA_LOG_ERR("Failed to allocate DMA host resources: %s", doca_error_get_descr(result));
		return result;
	}

	/* Allow exporting the mmap to DPU for read only operations */
	result = doca_mmap_set_permissions(state.src_mmap, DOCA_ACCESS_FLAG_PCI_READ_ONLY);
	if (result != DOCA_SUCCESS) {
		DOCA_LOG_ERR("Failed to set mmap permissions: %s", doca_error_get_descr(result));
		goto destroy_resources;
	}

	/* Populate the memory map with the allocated memory */
	result = doca_mmap_set_memrange(state.src_mmap, src_buffer, src_buffer_size);
	if (result != DOCA_SUCCESS) {
		DOCA_LOG_ERR("Failed to set memory range for source mmap: %s", doca_error_get_descr(result));
		goto destroy_resources;
	}

	result = doca_mmap_start(state.src_mmap);
	if (result != DOCA_SUCCESS) {
		DOCA_LOG_ERR("Failed to start source mmap: %s", doca_error_get_descr(result));
		goto destroy_resources;
	}

	/* Log buffer size in human-readable form before the most hardware-intensive step */
	{
		const char *unit = (src_buffer_size >= 1048576) ? "MB" : "KB";
		double sz = (src_buffer_size >= 1048576)
			    ? (double)src_buffer_size / 1048576.0
			    : (double)src_buffer_size / 1024.0;
		DOCA_LOG_INFO("Buffer prepared: %.1f %s (%zu bytes) at %p",
			      sz, unit, src_buffer_size, (void *)src_buffer);
	}

	/* Export DOCA mmap — drives PCIe memory registration via kernel driver */
	clock_gettime(CLOCK_MONOTONIC, &t_export_start);
	result = doca_mmap_export_pci(state.src_mmap, state.dev, &export_desc, &export_desc_len);
	clock_gettime(CLOCK_MONOTONIC, &t_export_end);
	if (result != DOCA_SUCCESS) {
		DOCA_LOG_ERR("Failed to start export source mmap: %s", doca_error_get_descr(result));
		goto destroy_resources;
	}
	export_ms = (t_export_end.tv_sec  - t_export_start.tv_sec)  * 1e3
		  + (t_export_end.tv_nsec - t_export_start.tv_nsec) * 1e-6;
	DOCA_LOG_INFO("doca_mmap_export_pci completed in %.3f ms (desc_len=%zu B)",
		      export_ms, export_desc_len);

	DOCA_LOG_INFO("Please copy %s and %s to the DPU and run DMA Copy DPU sample",
		      export_desc_file_path,
		      buffer_info_file_name);

	/* Save export desc and buffer info — user must transfer these files to the DPU */
	clock_gettime(CLOCK_MONOTONIC, &t_file_start);
	result = save_config_info_to_files(export_desc,
					   export_desc_len,
					   src_buffer,
					   src_buffer_size,
					   export_desc_file_path,
					   buffer_info_file_name);
	clock_gettime(CLOCK_MONOTONIC, &t_file_end);
	if (result != DOCA_SUCCESS) {
		DOCA_LOG_ERR("Failed to save configurations information: %s", doca_error_get_descr(result));
		goto destroy_resources;
	}
	clock_gettime(CLOCK_MONOTONIC, &t_setup_end);
	file_ms  = (t_file_end.tv_sec   - t_file_start.tv_sec)   * 1e3
		 + (t_file_end.tv_nsec  - t_file_start.tv_nsec)  * 1e-6;
	total_ms = (t_setup_end.tv_sec  - t_setup_start.tv_sec)  * 1e3
		 + (t_setup_end.tv_nsec - t_setup_start.tv_nsec) * 1e-6;
	DOCA_LOG_INFO("File export completed in %.3f ms", file_ms);
	DOCA_LOG_INFO("Total host setup time:  %.3f ms", total_ms);
	DOCA_LOG_INFO("Host is READY -- export desc: %s | buffer info: %s",
		      export_desc_file_path, buffer_info_file_name);

	/* Wait for enter which means that the requester has finished reading */
	DOCA_LOG_INFO("Wait till the DPU has finished and press enter");
	while (enter != '\r' && enter != '\n')
		enter = getchar();

destroy_resources:
	tmp_result = destroy_dma_host_resources(&state);
	if (tmp_result != DOCA_SUCCESS) {
		DOCA_ERROR_PROPAGATE(result, tmp_result);
		DOCA_LOG_ERR("Failed to destroy DMA host resources: %s", doca_error_get_descr(tmp_result));
	}

	return result;
}
