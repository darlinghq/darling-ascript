global g
property p : 0
property q : "a"
set r to {p, q}
try
	set r to r & g
end try
set g to 5
set v to 3
set p to p + 1
set q to q & "b"
return r
