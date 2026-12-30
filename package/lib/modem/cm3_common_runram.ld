PHDRS
{
	flash PT_LOAD FLAGS(5);
	exidx 0x70000001 FLAGS(4);
	ram_text PT_LOAD FLAGS(5);
	ram_data PT_LOAD FLAGS(6);
	ram_bss PT_LOAD FLAGS(6);
	buffer_pool PT_LOAD FLAGS(6);
	retention_info PT_LOAD FLAGS(6);
	flash_tail PT_LOAD FLAGS(5);
}

SECTIONS
{
	.text :
	{
		__isr_vector_start = .;
		KEEP(*(.isr_vector))
		__isr_vector_end = .;
		/* lwIP/ATCMD hot path, grouped in flash (IS-1340).
		 * Checked after link by ./lib/modem/check_placement.py. */
		__text_hot_start = .;
		*nrc_lwip.c.o(.text.wlan_tcpip_input .text.wlan_tcpip_input.*)
		*sys_arch.c.o(.text.sys_mutex_trylock .text.sys_mutex_trylock.*)
		*nrc_lwip.c.o(.text.wlan_input_direct .text.wlan_input_direct.*)
		*nrc_lwip.c.o(.text.wlan_input_from_mbox .text.wlan_input_from_mbox.*)
		*pbuf.c.o(.text.pbuf_header_impl .text.pbuf_header_impl.*)
		*pbuf.c.o(.text.pbuf_add_header_impl .text.pbuf_add_header_impl.*)
		*ip4_addr.c.o(.text.ip4_addr_isbroadcast_u32 .text.ip4_addr_isbroadcast_u32.*)
		*sockets.c.o(.text.event_callback .text.event_callback.*)
		*sockets.c.o(.text.tryget_socket_unconn_nouse .text.tryget_socket_unconn_nouse.*)
		*sockets.c.o(.text.tryget_socket_unconn .text.tryget_socket_unconn.*)
		*sockets.c.o(.text.tryget_socket .text.tryget_socket.*)
		*sockets.c.o(.text.get_socket .text.get_socket.*)
		*sockets.c.o(.text.sock_inc_used .text.sock_inc_used.*)
		*sockets.c.o(.text.done_socket .text.done_socket.*)
		*atcmd_socket.c.o(.text._atcmd_socket_recv_handler .text._atcmd_socket_recv_handler.*)
		*lwip_socket.c.o(.text._lwip_socket_recv_len .text._lwip_socket_recv_len.*)
		*lwip_socket.c.o(.text._lwip_socket_get_recvlen .text._lwip_socket_get_recvlen.*)
		*sockets.c.o(.text.lwip_ioctl .text.lwip_ioctl.*)
		*lwip_socket.c.o(.text._lwip_socket_recv_udp .text._lwip_socket_recv_udp.*)
		*lwip_socket.c.o(.text._lwip_socket_get_type .text._lwip_socket_get_type.*)
		*sockets.c.o(.text.lwip_recvfrom_udp_raw .text.lwip_recvfrom_udp_raw.*)
		*sockets.c.o(.text.lwip_sock_make_addr .text.lwip_sock_make_addr.*)
		*netbuf.c.o(.text.netbuf_delete .text.netbuf_delete.*)
		*pbuf.c.o(.text.pbuf_free_header .text.pbuf_free_header.*)
		*pbuf.c.o(.text.pbuf_init_alloced_pbuf .text.pbuf_init_alloced_pbuf.*)
		*atcmd_socket.c.o(.text._atcmd_socket_recv_data .text._atcmd_socket_recv_data.*)
		*hif.c.o(.text._hif_write .text._hif_write.*)
		*hif_hspi.c.o(.text._hif_hspi_write .text._hif_hspi_write.*)
		*hif_hspi.c.o(.text._hif_hspi_queue_count .text._hif_hspi_queue_count.*)
		*hif_fifo.c.o(.text._hif_fifo_push_addr .text._hif_fifo_push_addr.*)
		*hif_hspi.c.o(.text._hif_hspi_queue_update .text._hif_hspi_queue_update.*)
		*hif_hspi.c.o(.text._hif_hspi_queue_event_to_host .text._hif_hspi_queue_event_to_host.*)
		*udp.c.o(.text.udp_input_local_match .text.udp_input_local_match.*)
		*hif_hspi.c.o(.text._hif_hspi_rxq_isr .text._hif_hspi_rxq_isr.*)
		*hif.c.o(.text._hif_rx_resume_isr .text._hif_rx_resume_isr.*)
		*hif.c.o(.text._hif_rx_task .text._hif_rx_task.*)
		*hif.c.o(.text._hif_read .text._hif_read.*)
		*hif_hspi.c.o(.text._hif_hspi_read .text._hif_hspi_read.*)
		*hif_fifo.c.o(.text._hif_fifo_pop_addr .text._hif_fifo_pop_addr.*)
		*hif.c.o(.text._hif_rx_suspend .text._hif_rx_suspend.*)
		*atcmd_core.c.o(.text.atcmd_receive_command .text.atcmd_receive_command.*)
		*atcmd_socket.c.o(.text._atcmd_socket_send_set .text._atcmd_socket_send_set.*)
		*atcmd_core.c.o(.text.atcmd_transmit_return .text.atcmd_transmit_return.*)
		*atcmd_core.c.o(.text.atcmd_receive_data .text.atcmd_receive_data.*)
		*atcmd_core.c.o(.text._atcmd_receive_data .text._atcmd_receive_data.*)
		*atcmd_socket.c.o(.text._atcmd_socket_send_data .text._atcmd_socket_send_data.*)
		*lwip_socket.c.o(.text._lwip_socket_send_udp .text._lwip_socket_send_udp.*)
		*sockets.c.o(.text.lwip_sendto .text.lwip_sendto.*)
		*netbuf.c.o(.text.netbuf_ref .text.netbuf_ref.*)
		*api_lib.c.o(.text.netconn_send .text.netconn_send.*)
		*api_lib.c.o(.text.netconn_sendto .text.netconn_sendto.*)
		*api_lib.c.o(.text.netconn_apimsg .text.netconn_apimsg.*)
		*tcpip.c.o(.text.tcpip_send_msg_wait_sem .text.tcpip_send_msg_wait_sem.*)
		*sys_arch.c.o(.text.sys_mutex_lock .text.sys_mutex_lock.*)
		*sys_arch.c.o(.text.sys_mutex_unlock .text.sys_mutex_unlock.*)
		*api_msg.c.o(.text.lwip_netconn_do_send .text.lwip_netconn_do_send.*)
		*udp.c.o(.text.udp_send .text.udp_send.*)
		*udp.c.o(.text.udp_sendto .text.udp_sendto.*)
		*ip4.c.o(.text.ip4_route .text.ip4_route.*)
		*udp.c.o(.text.udp_sendto_if .text.udp_sendto_if.*)
		*inet_chksum.c.o(.text.inet_chksum .text.inet_chksum.*)
		*ip4.c.o(.text.ip4_output_if .text.ip4_output_if.*)
		*ip4.c.o(.text.ip4_output_if_src .text.ip4_output_if_src.*)
		*ip4.c.o(.text.ip4_output_if_opt .text.ip4_output_if_opt.*)
		*etharp.c.o(.text.etharp_output_to_arp_index .text.etharp_output_to_arp_index.*)
		*ethernet.c.o(.text.ethernet_output .text.ethernet_output.*)
		*wlif.c.o(.text.low_level_output .text.low_level_output.*)
		*mem.c.o(.text.plug_holes .text.plug_holes.*)
		*sys_arch.c.o(.text.sys_sem_signal .text.sys_sem_signal.*)
		*sys_arch.c.o(.text.sys_arch_sem_wait .text.sys_arch_sem_wait.*)
		__text_hot_end = .;
		/* *(.text) */
		/* *(.text*) */
		*(EXCLUDE_FILE(
				/* Driver files */
				*driver_nrc.c.o
				*driver_nrc_debug.c.o
				*driver_nrc_event_mgr.c.o
				*driver_nrc_ps.c.o
				*driver_nrc_rx_agg.c.o
				*driver_nrc_rx.c.o
				*driver_nrc_scan.c.o
				*driver_nrc_tx_agg.c.o
				*driver_nrc_tx.c.o
				/* LMAC files */
				*lmac_11ah.c.o
				*lmac_common.c.o
				*lmac_config.c.o
				*lmac_downlink.c.o
				*lmac_drv.c.o
				*lmac_duty_cycle.c.o
				*lmac_lib-rom.c.o
				*lmac_mic_scan.c.o
				*lmac_modem_detection.c.o
				*lmac_modem_recovery.c.o
				*lmac_ps_common.c.o
				*lmac_queue_manager_11ah.c.o
				*lmac_queue_manager.c.o
				*lmac_rate_control.c.o
				*lmac_stats.c.o
				*lmac_twt_common.c.o
				*lmac_util.c.o
				*lmac_apf.c.o
				*lmac_apf_ps.c.o
				*lmac_band.c.o
				*util_cmd_lmac_indirect.c.o
				*util_cmd_lmac_indirect-rom.c.o
				/* UMAC files */
				*umac_s1g_agent.c.o
				*umac_s1g_channel.c.o
				*umac_s1g_channel-rom.c.o
				*umac_s1g_elementhook.c.o
				*umac_s1g_framehook.c.o
				*umac_s1g_hookmanager.c.o
				*umac_s1g_ie_manager.c.o
				*umac_s1g_join_handler.c.o
				*umac_s1g_pv1.c.o
				*umac_s1g_scan_handler.c.o
				*umac_s1g_tim_handler.c.o
				*umac_wim_builder.c.o
				*umac_wim_builder-rom.c.o
				/* Bignum files */
				*bignum.c.o
				*bignum_core.c.o
				*bignum_mont_hw.c.o
				*bignum_mont_nrc.c.o
				*bignum_hw.c.o
				*bignum_mod.c.o
				*bignum_mod_raw.c.o
				*drv_sec.c.o
		).text)
		*(EXCLUDE_FILE(
				/* Driver files */
				*driver_nrc.c.o
				*driver_nrc_debug.c.o
				*driver_nrc_event_mgr.c.o
				*driver_nrc_ps.c.o
				*driver_nrc_rx_agg.c.o
				*driver_nrc_rx.c.o
				*driver_nrc_scan.c.o
				*driver_nrc_tx_agg.c.o
				*driver_nrc_tx.c.o
				/* LMAC files */
				*lmac_11ah.c.o
				*lmac_common.c.o
				*lmac_config.c.o
				*lmac_downlink.c.o
				*lmac_drv.c.o
				*lmac_duty_cycle.c.o
				*lmac_lib-rom.c.o
				*lmac_mic_scan.c.o
				*lmac_modem_detection.c.o
				*lmac_modem_recovery.c.o
				*lmac_ps_common.c.o
				*lmac_queue_manager_11ah.c.o
				*lmac_queue_manager.c.o
				*lmac_rate_control.c.o
				*lmac_stats.c.o
				*lmac_twt_common.c.o
				*lmac_util.c.o
				*lmac_apf.c.o
				*lmac_apf_ps.c.o
				*lmac_band.c.o
				*util_cmd_lmac_indirect.c.o
				*util_cmd_lmac_indirect-rom.c.o
				/* UMAC files */
				*umac_s1g_agent.c.o
				*umac_s1g_channel.c.o
				*umac_s1g_channel-rom.c.o
				*umac_s1g_elementhook.c.o
				*umac_s1g_framehook.c.o
				*umac_s1g_hookmanager.c.o
				*umac_s1g_ie_manager.c.o
				*umac_s1g_join_handler.c.o
				*umac_s1g_pv1.c.o
				*umac_s1g_scan_handler.c.o
				*umac_s1g_tim_handler.c.o
				*umac_wim_builder.c.o
				*umac_wim_builder-rom.c.o
				/* Bignum files */
				*bignum.c.o
				*bignum_core.c.o
				*bignum_mont_hw.c.o
				*bignum_mont_nrc.c.o
				*bignum_hw.c.o
				*bignum_mod.c.o
				*bignum_mod_raw.c.o
				*drv_sec.c.o
				/* lwIP/ATCMD files with RAM functions: rest in .text_tail */
				*/api_lib.c.o *:api_lib.c.o
				*/api_msg.c.o *:api_msg.c.o
				*/sockets.c.o *:sockets.c.o
				*/tcpip.c.o *:tcpip.c.o
				*/inet_chksum.c.o *:inet_chksum.c.o
				*/etharp.c.o *:etharp.c.o
				*/ip4.c.o *:ip4.c.o
				*/mem.c.o *:mem.c.o
				*/memp.c.o *:memp.c.o
				*/pbuf.c.o *:pbuf.c.o
				*/udp.c.o *:udp.c.o
				*/ethernet.c.o *:ethernet.c.o
				*/sys_arch.c.o *:sys_arch.c.o
				*/wlif.c.o *:wlif.c.o
				*/atcmd_core.c.o *:atcmd_core.c.o
				*/atcmd_socket.c.o *:atcmd_socket.c.o
				*/hif_fifo.c.o *:hif_fifo.c.o
				*/hif_hspi.c.o *:hif_hspi.c.o
				*/hif_uart.c.o *:hif_uart.c.o
				*/lwip_socket.c.o *:lwip_socket.c.o
		).text*)

		. = ALIGN(4);
		PROVIDE_HIDDEN (__preinit_array_start = .);
		KEEP(*(.preinit_array))
		PROVIDE_HIDDEN (__preinit_array_end = .);

		. = ALIGN(4);
		PROVIDE_HIDDEN (__init_array_start = .);
		KEEP(*(SORT(.init_array.*)))
		KEEP(*(.init_array))
		PROVIDE_HIDDEN (__init_array_end = .);

		. = ALIGN(4);
		PROVIDE_HIDDEN (__fini_array_start = .);
		KEEP(*(SORT(.fini_array.*)))
		KEEP(*(.fini_array))
		PROVIDE_HIDDEN (__fini_array_end = .);

		KEEP(*(.init))
		KEEP(*(.fini))

		*crtbegin.o(.ctors)
		*crtbegin?.o(.ctors)
		*(EXCLUDE_FILE(*crtend?.o *crtend.o) .ctors)
		*(SORT(.ctors.*))
		*(.ctors)

 		*crtbegin.o(.dtors)
 		*crtbegin?.o(.dtors)
 		*(EXCLUDE_FILE(*crtend?.o *crtend.o) .dtors)
 		*(SORT(.dtors.*))
 		*(.dtors)

		*(.rodata*)
		*(.rodata)
		*(.glue_7)
		*(.glue_7t)
		*(.gnu.linkonce.r.*)
		*(.gnu.linkonce.d.*);
/*
		*(.data.impure_data);
		*(.data._impure_ptr);
*/
		*(.got);
		KEEP(*(.eh_frame*))
		. = ALIGN(4);
		_etext = .;

	} > FLASH :flash

	.ARM.extab :
	{
		*(.ARM.extab* .gnu.linkonce.armextab.*)
	} > FLASH :flash

	__exidx_start = .;
	.ARM.exidx :
	{
		*(.ARM.exidx* .gnu.linkonce.armexidx.*)
	} > FLASH :flash :exidx
	__exidx_end = .;

	. = ALIGN(4);
	PROVIDE(__etext = .);

	.ram_text :
	{
		__data_load__ = LOADADDR(.ram_text);
		__data_start__ = .;
		*(vtable)
		. = ALIGN(4);

		/* executed on ram (object unit) */
		/* Driver files */
		KEEP(*driver_nrc.c.o(.text* .rodata*))
		KEEP(*driver_nrc_debug.c.o(.text* .rodata*))
		KEEP(*driver_nrc_event_mgr.c.o(.text* .rodata*))
		KEEP(*driver_nrc_ps.c.o(.text* .rodata*))
		KEEP(*driver_nrc_rx_agg.c.o(.text* .rodata*))
		KEEP(*driver_nrc_rx.c.o(.text* .rodata*))
		KEEP(*driver_nrc_scan.c.o(.text* .rodata*))
		KEEP(*driver_nrc_tx_agg.c.o(.text* .rodata*))
		KEEP(*driver_nrc_tx.c.o(.text* .rodata*))
		/* LMAC files */
		KEEP(*lmac_11ah.c.o(.text* .rodata*))
		KEEP(*lmac_common.c.o(.text* .rodata*))
		KEEP(*lmac_config.c.o(.text* .rodata*))
		KEEP(*lmac_downlink.c.o(.text* .rodata*))
		KEEP(*lmac_drv.c.o(.text* .rodata*))
		KEEP(*lmac_duty_cycle.c.o(.text* .rodata*))
		KEEP(*lmac_lib-rom.c.o(.text* .rodata*))
		KEEP(*lmac_mic_scan.c.o(.text* .rodata*))
		KEEP(*lmac_modem_detection.c.o(.text* .rodata*))
		KEEP(*lmac_modem_recovery.c.o(.text* .rodata*))
		KEEP(*lmac_ps_common.c.o(.text* .rodata*))
		KEEP(*lmac_queue_manager_11ah.c.o(.text* .rodata*))
		KEEP(*lmac_queue_manager.c.o(.text* .rodata*))
		KEEP(*lmac_rate_control.c.o(.text* .rodata*))
		KEEP(*lmac_stats.c.o(.text* .rodata*))
		KEEP(*lmac_twt_common.c.o(.text* .rodata*))
		KEEP(*lmac_util.c.o(.text* .rodata*))
		KEEP(*lmac_apf.c.o(.text* .rodata*))
		KEEP(*lmac_apf_ps.c.o(.text* .rodata*))
		KEEP(*lmac_band.c.o(.text* .rodata*))
		KEEP(*util_cmd_lmac_indirect.c.o(.text* .rodata*))
		KEEP(*util_cmd_lmac_indirect-rom.c.o(.text* .rodata*))
		/* UMAC files */
		KEEP(*umac_s1g_agent.c.o(.text* .rodata*))
		KEEP(*umac_s1g_channel.c.o(.text* .rodata*))
		KEEP(*umac_s1g_channel-rom.c.o(.text* .rodata*))
		KEEP(*umac_s1g_elementhook.c.o(.text* .rodata*))
		KEEP(*umac_s1g_framehook.c.o(.text* .rodata*))
		KEEP(*umac_s1g_hookmanager.c.o(.text* .rodata*))
		KEEP(*umac_s1g_ie_manager.c.o(.text* .rodata*))
		KEEP(*umac_s1g_join_handler.c.o(.text* .rodata*))
		KEEP(*umac_s1g_pv1.c.o(.text* .rodata*))
		KEEP(*umac_s1g_scan_handler.c.o(.text* .rodata*))
		KEEP(*umac_s1g_tim_handler.c.o(.text* .rodata*))
		KEEP(*umac_wim_builder.c.o(.text* .rodata*))
		KEEP(*umac_wim_builder-rom.c.o(.text* .rodata*))
		/* Keep referenced bignum code in RAM; collect unused API sections. */
		*bignum.c.o(.text* .rodata*)
		*bignum_core.c.o(.text* .rodata*)
		*bignum_mont_hw.c.o(.text* .rodata*)
		*bignum_mont_nrc.c.o(.text* .rodata*)
		/* Keep used HW helpers in RAM; unused API sections may be collected. */
		*bignum_hw.c.o(.text* .rodata*)
		*bignum_mod.c.o(.text* .rodata*)
		*bignum_mod_raw.c.o(.text* .rodata*)
		KEEP(*drv_sec.c.o(.text* .rodata*))
		. = ALIGN(4);

		/* executed on ram (function unit) */
		*(.run_ram*)
		. = ALIGN(4);

		*(.sfc_code_nc*)
		/* lwIP/ATCMD UDP data path in RAM (IS-1340) */
		*api_lib.c.o(.text.netconn_recv_data .text.netconn_recv_data.* .text.netconn_recv_udp_raw_netbuf_flags .text.netconn_recv_udp_raw_netbuf_flags.*)
		*api_msg.c.o(.text.recv_udp .text.recv_udp.*)
		*sockets.c.o(.text.lwip_recvfrom .text.lwip_recvfrom.* .text._lwip_sendto .text._lwip_sendto.*)
		*tcpip.c.o(.text.tcpip_thread .text.tcpip_thread.* .text.tcpip_inpkt .text.tcpip_inpkt.* .text.tcpip_input .text.tcpip_input.*)
		*inet_chksum.c.o(.text.lwip_standard_chksum .text.lwip_standard_chksum.* .text.inet_cksum_pseudo_base .text.inet_cksum_pseudo_base.* .text.inet_chksum_pseudo .text.inet_chksum_pseudo.* .text.ip_chksum_pseudo .text.ip_chksum_pseudo.*)
		*etharp.c.o(.text.etharp_output .text.etharp_output.*)
		*ip4.c.o(.text.ip4_input .text.ip4_input.* .text.ip4_output_if_opt_src .text.ip4_output_if_opt_src.*)
		*mem.c.o(.text.mem_malloc .text.mem_malloc.* .text.mem_free .text.mem_free.*)
		*memp.c.o(.text.do_memp_malloc_pool .text.do_memp_malloc_pool.* .text.memp_malloc .text.memp_malloc.* .text.do_memp_free_pool .text.do_memp_free_pool.* .text.memp_free .text.memp_free.*)
		*pbuf.c.o(.text.pbuf_alloc .text.pbuf_alloc.* .text.pbuf_add_header .text.pbuf_add_header.* .text.pbuf_remove_header .text.pbuf_remove_header.* .text.pbuf_free .text.pbuf_free.* .text.pbuf_copy_partial .text.pbuf_copy_partial.*)
		*udp.c.o(.text.udp_input .text.udp_input.* .text.udp_sendto_if_src .text.udp_sendto_if_src.*)
		*ethernet.c.o(.text.ethernet_input .text.ethernet_input.*)
		*sys_arch.c.o(.text.sys_arch_protect .text.sys_arch_protect.* .text.sys_arch_unprotect .text.sys_arch_unprotect.* .text.sys_mbox_trypost .text.sys_mbox_trypost.* .text.sys_arch_mbox_fetch .text.sys_arch_mbox_fetch.* .text.sys_arch_mbox_tryfetch .text.sys_arch_mbox_tryfetch.*)
		*wlif.c.o(.text.lwif_input .text.lwif_input.*)
		*atcmd_core.c.o(.text.atcmd_receive .text.atcmd_receive.* .text.atcmd_transmit .text.atcmd_transmit.*)
		*atcmd_socket.c.o(.text.__atcmd_socket_send_data .text.__atcmd_socket_send_data.* .text.__atcmd_socket_recv_handler .text.__atcmd_socket_recv_handler.* .text.atcmd_socket_send_data .text.atcmd_socket_send_data.*)
		*hif_fifo.c.o(.text._hif_fifo_read .text._hif_fifo_read.* .text._hif_fifo_write .text._hif_fifo_write.*)
		*hif_hspi.c.o(.text.__hif_hspi_read .text.__hif_hspi_read.* .text.__hif_hspi_write .text.__hif_hspi_write.*)
		*hif_uart.c.o(.text.hif_uart_write .text.hif_uart_write.*)
		*lwip_socket.c.o(.text.__lwip_socket_send .text.__lwip_socket_send.* .text.__lwip_socket_recv .text.__lwip_socket_recv.*)
		. = ALIGN(4);
		__sfc_code_nc_end__ = .;
		*(.sfc_code_c*)
		. = ALIGN(4);
	} > RAM AT>FLASH :ram_text

	.data :
	{
		*(.data)
		*(.data*)
		. = ALIGN(4);
		__measure_cpu_start = .;
		*(.measure_cpu)
		__measure_cpu_end = .;
		KEEP(*(.jcr*))
		. = ALIGN(4);
		KEEP(*(SORT(.nrc_cmd*)));
		. = ALIGN(4);
		*(.data.impure_data);
		*(.data._impure_ptr);
		. = ALIGN(4);
		PROVIDE(__data_end__ = .);
		_edata = .;
	} > RAM AT>FLASH :ram_data

	PROVIDE(__dstart__ = __data_start__);

	.bssreloc (NOLOAD)  :
	{
		PROVIDE(__bss_start__ = .);
		. = ALIGN(4);
		*(.bss*)
		. = ALIGN(4);
		*(COMMON)
		. = ALIGN(4);
		PROVIDE(__bss_end__ = .);
	} > RAM :ram_bss

	PROVIDE(__ebss = .);
	. = ALIGN(4);

	.buffer_pool (NOLOAD) :
	{
		PROVIDE(__buffer_pool_start__ = .);
		. = ALIGN(4);
		*(.buffer)
		. = ALIGN(4);
		PROVIDE(__buffer_pool_end__ = .);
	} > RAM :buffer_pool

	.pp_buf (NOLOAD) :
	{
		PROVIDE(__pageprog_buf_start__ = .);
		. = ALIGN(4);
		*(.ppbuf)
		. = ALIGN(4);
		PROVIDE(__pageprog_buf_end__ = .);
	} > PP_BUF :buffer_pool

	.retention_info (NOLOAD) :
	{
		PROVIDE(__retention_info_start__ = .);
		*(.retention_info*);
		. = ALIGN(4);
		PROVIDE(__retention_info_end__ = .);
	} > RETENTION_INFO :retention_info

	.retain :
	{
		__retention_load__ = LOADADDR(.retain);
		PROVIDE(__retention_start__ = .);
		*(.retent);
		. = ALIGN(4);
		PROVIDE(__retention_end__ = .);
	} > RETENTION AT>FLASH :retention_info

	/* Flash code of the files whose RAM functions .ram_text takes: after
	 * every load image, since .text matches first. */
	.text_tail :
	{
		*/api_lib.c.o(.text*) *:api_lib.c.o(.text*)
		*/api_msg.c.o(.text*) *:api_msg.c.o(.text*)
		*/sockets.c.o(.text*) *:sockets.c.o(.text*)
		*/tcpip.c.o(.text*) *:tcpip.c.o(.text*)
		*/inet_chksum.c.o(.text*) *:inet_chksum.c.o(.text*)
		*/etharp.c.o(.text*) *:etharp.c.o(.text*)
		*/ip4.c.o(.text*) *:ip4.c.o(.text*)
		*/mem.c.o(.text*) *:mem.c.o(.text*)
		*/memp.c.o(.text*) *:memp.c.o(.text*)
		*/pbuf.c.o(.text*) *:pbuf.c.o(.text*)
		*/udp.c.o(.text*) *:udp.c.o(.text*)
		*/ethernet.c.o(.text*) *:ethernet.c.o(.text*)
		*/sys_arch.c.o(.text*) *:sys_arch.c.o(.text*)
		*/wlif.c.o(.text*) *:wlif.c.o(.text*)
		*/atcmd_core.c.o(.text*) *:atcmd_core.c.o(.text*)
		*/atcmd_socket.c.o(.text*) *:atcmd_socket.c.o(.text*)
		*/hif_fifo.c.o(.text*) *:hif_fifo.c.o(.text*)
		*/hif_hspi.c.o(.text*) *:hif_hspi.c.o(.text*)
		*/hif_uart.c.o(.text*) *:hif_uart.c.o(.text*)
		*/lwip_socket.c.o(.text*) *:lwip_socket.c.o(.text*)
		. = ALIGN(4);
	} > FLASH :flash_tail

	PROVIDE(end = .);
	PROVIDE(__CODE_START = ORIGIN(FLASH));
	PROVIDE(__DATA_START = ORIGIN(RAM));
	PROVIDE(__DATA_END = ORIGIN(RAM) + LENGTH(RAM));
	PROVIDE(__STACK_TOP = ORIGIN(RAM) + LENGTH(RAM) + STACK_SIZE);
	PROVIDE(__STACK_LIMIT = ORIGIN(RAM) + LENGTH(RAM));
	PROVIDE(__MEASURE_CPU_START = __measure_cpu_start);
	PROVIDE(__MEASURE_CPU_END = __measure_cpu_end);
}

ASSERT(SIZEOF(.pp_buf) == 0 && SIZEOF(.retain) == 0,
       ".pp_buf/.retain are not empty: give them their own PHDRS entry")

/* Fast connect's do-not-restore mark (lib/nvs_flash/include/nvs_fc_norestore.h):
 * firmware built with fast connect and NVS built without it lose the mark. */
ASSERT(!DEFINED(nrc_fc_lib_has_fast_connect) || !DEFINED(nvs_open) || DEFINED(nrc_fc_nvs_has_fast_connect),
       "NVS (lib/nvs_flash) is built without CONFIG_FAST_CONNECT but the library has fast connect: build NVS with the library's CONFIG_FAST_CONNECT")
