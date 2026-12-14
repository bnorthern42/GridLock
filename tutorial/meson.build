# Architecture-gated native assembly tutorial targets.
asm_cc_prog = find_program('gcc', 'clang', 'cc', required: false)
if asm_cc_prog.found()
  if host_machine.cpu_family() == 'x86_64'
    custom_target('x86_64_asm_demo_bin',
      input: 'x86_64_asm_demo.s',
      output: 'x86_64_asm_demo',
      command: [asm_cc_prog, '-g', '-no-pie', '@INPUT@', '-o', '@OUTPUT@'],
      build_by_default: true,
    )
  elif host_machine.cpu_family() == 'aarch64'
    custom_target('armv8_asm_demo_bin',
      input: 'armv8_asm_demo.s',
      output: 'armv8_asm_demo',
      command: [asm_cc_prog, '-g', '@INPUT@', '-o', '@OUTPUT@'],
      build_by_default: true,
    )
  endif
endif
