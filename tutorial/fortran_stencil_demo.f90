! GridLock Interactive Tutorial: Fortran 2008 Allocatable 2D Stencil & Custom Lower Bounds
! ----------------------------------------------------------------------------------------
! Demonstrates:
!   1. Allocatable 2D arrays with custom non-1 lower bounds (`allocate(u(0:nx+1, -1:ny))`).
!   2. Assumed-shape array arguments (`real(8), intent(in) :: src(0:, -1:)`) inspected via
!      GridLock's FortranArrayDescriptorResolver (gfortran / ifx bounds, extents, col-major).
!   3. fortls LSP diagnostics, Go to Definition, Hover, Document Symbols, and Autocomplete.
!   4. Cross-rank/slice inspection in DifferentialGrid and 2D Heatmap in ArrayPlotDialog.

module stencil_kernel_mod
  implicit none
  private
  public :: stencil_params_t, stencil_step, compute_checksum

  type :: stencil_params_t
    real(8) :: alpha = 0.25d0
    integer :: iterations = 4
  end type stencil_params_t

contains

  subroutine stencil_step(src, dst, alpha)
    real(8), intent(in)  :: src(0:, -1:)
    real(8), intent(out) :: dst(0:, -1:)
    real(8), intent(in)  :: alpha
    integer :: i, j, ix_hi, iy_hi

    ix_hi = ubound(src, 1) - 1
    iy_hi = ubound(src, 2) - 1
    dst = src

    do j = 0, iy_hi
      do i = 1, ix_hi
        dst(i, j) = (1.0d0 - 4.0d0 * alpha) * src(i, j) + alpha * ( &
            src(i - 1, j) + src(i + 1, j) + src(i, j - 1) + src(i, j + 1) )
      end do
    end do
  end subroutine stencil_step

  pure real(8) function compute_checksum(field) result(total)
    real(8), intent(in) :: field(0:, -1:)
    total = sum(field)
  end function compute_checksum

end module stencil_kernel_mod

program fortran_stencil_demo
  use stencil_kernel_mod, only : stencil_params_t, stencil_step, compute_checksum
  implicit none

  integer, parameter :: nx = 6, ny = 5
  type(stencil_params_t) :: cfg
  real(8), allocatable :: grid(:, :), next_grid(:, :)
  integer :: step, i, j
  real(8) :: checksum

  allocate(grid(0:nx + 1, -1:ny))
  allocate(next_grid(0:nx + 1, -1:ny))

  grid = 0.0d0
  do j = -1, ny
    do i = 0, nx + 1
      if (i == 0 .or. i == nx + 1 .or. j == -1 .or. j == ny) then
        grid(i, j) = 1.0d0
      end if
    end do
  end do

  do step = 1, cfg%iterations
    call stencil_step(grid, next_grid, cfg%alpha)
    grid = next_grid
  end do

  checksum = compute_checksum(grid)
  print '(A,F10.4,A,I0,A,I0,A)', '[Fortran Stencil Demo] checksum=', checksum, &
      ' shape=(', size(grid, 1), 'x', size(grid, 2), ')'

  deallocate(grid, next_grid)
end program fortran_stencil_demo
