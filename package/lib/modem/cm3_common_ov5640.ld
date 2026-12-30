PHDRS
{
	flash PT_LOAD FLAGS(5);
	exidx 0x70000001 FLAGS(4);
	ram_text PT_LOAD FLAGS(5);
	ram_data PT_LOAD FLAGS(6);
	ram_bss PT_LOAD FLAGS(6);
	buffer_pool PT_LOAD FLAGS(6);
	img_buf PT_LOAD FLAGS(6);
	retention_info PT_LOAD FLAGS(6);
}

SECTIONS
{
	.text :
	{
		__isr_vector_start = .;
		KEEP(*(.isr_vector))
		__isr_vector_end = .;
		*(.text)
		*(.text*)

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

		*(.sfc_code_nc*)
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

	.uninit (NOLOAD) :
	{
		PROVIDE(__uninit_start__ = .);
		. = ALIGN(4);
		*(.uninit)
		. = ALIGN(4);
		PROVIDE(__uninit_end__ = .);
	} > RAM :ram_bss

	.buffer_pool (NOLOAD) :
	{
		PROVIDE(__buffer_pool_start__ = .);
		. = ALIGN(4);
		*(.buffer)
		. = ALIGN(4);
		PROVIDE(__buffer_pool_end__ = .);
	} > RAM :buffer_pool

	.img_buf (NOLOAD) :
	{
		PROVIDE(__image_buf_start__ = .);
		. = ALIGN(4);
		*(.imgbuf)
		. = ALIGN(4);
		PROVIDE(__image_buf_end__ = .);
	} > IMG_BUF :img_buf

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
