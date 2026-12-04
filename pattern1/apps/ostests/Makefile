default:
	cd ostests; make

clean:
	cd ostests; make clean

.PHONY: run

# Run on an already formatted test disk. Both invocations use the same image.
# On shell exit (trap 0), remove the temporary log and restore terminal settings
# if standard output is a terminal (-t 1). This also runs after a failed test.
run:
	@cd ../../bin && \
	log=$$(mktemp) && \
	trap 'rm -f "$$log"; if [ -t 1 ]; then ee469_fixterminal; fi' 0 && \
	run_phase() { \
		status=0; \
		dlxsim -x os.dlx.obj -a -D "$$1" -u ostests.dlx.obj >"$$log" 2>&1 || status=$$?; \
		cat "$$log"; \
		if [ "$$status" -ne 0 ] || ! grep -Fq "$$2" "$$log"; then \
			printf 'Q4 phase %s failed (simulator exit %s, expected %s)\n' "$$1" "$$status" "$$2" >&2; \
			return 1; \
		fi; \
	} && \
	run_phase W 'Q4 WRITE PASS' && \
	run_phase P 'Q4 PERSISTENCE PASS'
